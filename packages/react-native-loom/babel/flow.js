'use strict';

const SIGNAL_VALUE_PROPS = new Set(['value']);
const SIGNAL_TEXT_INPUT_PROPS = new Set(['value', 'selection']);

/**
 * Where Loom state flows, across the project. The `reactive` feature tracks a component when its render reads Loom
 * state, and Loom state comes only from Loom: a signal or store factory, a Loom hook. From there it can reach a
 * component through a module export, a JSX prop (forwarded with `{...props}` too), a context provider, a hook's
 * parameter or return value, or a helper's argument. Libraries only ever get a snapshot (a plain copy), so what they
 * hand back is plain.
 *
 * Each file is summarised once (`summarize`): its imports and exports, its module bindings, and for each function
 * what its render reads, which app functions it calls with what, and what it returns; plus every JSX element that
 * passes values to an app component or a context. Values in a summary are refs, small JSON arrays:
 *
 *   ['no'] ['doubt'] ['loom', kind]       plain / may be Loom state / Loom state ('signal' | 'store' | undefined)
 *   ['local', file, name]                 a module binding of `file`
 *   ['ext', file, name]                   an export of `file` ('default' included)
 *   ['ns', file]                          `import * as ns` of `file`
 *   ['fn', file, id] ['context', file, name]
 *   ['prop', file, id, name]              prop `name` of component `id` ('*': the props object)
 *   ['hparam', file, id, i]               parameter i of hook `id`, from every call
 *   ['param', i]                          parameter i of the helper being evaluated, from this call
 *   ['ctx', ref]                          useContext(ref)
 *   ['call', ref, [args]]                 what calling an app function returns
 *   ['pkg', ref]                          what a function the index cannot see returns: doubt if `ref` is Loom state
 *   ['join', ...refs]
 *
 * The solver joins every prop, hook parameter and context over all the sites that feed it, to a fixed point (the
 * project index: babel/flowIndex.js), then answers per component: does its render read something that is, or may be,
 * Loom state. A component that escapes into app code as a value (`{Home}` in an object, a prop of an app component)
 * has callers the index cannot see: its props are doubt.
 */
const fs = require('fs');
const nodePath = require('path');

const SUMMARY_VERSION = 3;
const SOURCES = new Set(['react-native-loom', 'react-native/Libraries/Loom']);
const FACTORIES = {
  signal: 'signal',
  computed: 'signal',
  useLoomSignal: 'signal',
  useLoomComputed: 'signal',
  createStore: 'store',
  useLoomStore: 'store',
};
const NO = Object.freeze(['no']);
const DOUBT = Object.freeze(['doubt']);
const NONE = 0;
const MAYBE = 1;
const LOOM = 2;
// Callbacks that do not run while the component renders: a read in them is not a render read.
const NOT_RENDER_CALLBACKS = new Set([
  'useEffect', 'useLayoutEffect', 'useInsertionEffect', 'useCallback', 'useImperativeHandle', 'useLoomEffect',
  'useLoomLayoutEffect', 'useLoomMount', 'useLoomComputed', 'computed', 'effect', 'batch', 'untracked', 'setTimeout',
  'setInterval', 'requestAnimationFrame', 'queueMicrotask', 'derive',
]);
// Reanimated and worklets: their callbacks run on the UI runtime or when a shared value changes, never during the
// render, and a shared value's `.value` is not Loom state.
const WORKLET_CALLBACKS = new Set([
  'useAnimatedStyle', 'useAnimatedProps', 'useDerivedValue', 'useAnimatedReaction', 'useAnimatedScrollHandler',
  'useAnimatedGestureHandler', 'useFrameCallback', 'useWorkletCallback', 'runOnUI', 'runOnJS', 'scheduleOnUI',
  'scheduleOnRN', 'withTiming', 'withSpring', 'withDecay', 'withDelay', 'withSequence', 'withRepeat',
]);
const SHARED_VALUE_FACTORIES = new Set(['useSharedValue', 'useDerivedValue', 'makeMutable', 'useScrollViewOffset', 'useScrollOffset']);
// Element callbacks: `base.map(item => ...)` hands the callback elements of `base`.
const ELEMENT_CALLBACKS = new Set([
  'map', 'forEach', 'filter', 'find', 'findLast', 'findIndex', 'some', 'every', 'flatMap', 'sort', 'toSorted',
]);
const GLOBAL_OBJECTS = new Set([
  'Object', 'Array', 'JSON', 'Math', 'Promise', 'String', 'Number', 'Boolean', 'Date', 'Reflect', 'console', 'Intl',
  'Symbol', 'Map', 'Set', 'WeakMap', 'WeakSet', 'Error',
]);
const SOURCE_EXTENSIONS = ['.tsx', '.ts', '.jsx', '.js'];
const PLATFORMS = ['', '.native', '.ios', '.android'];

function isRef(ref, kind) {
  return Array.isArray(ref) && ref[0] === kind;
}

function join(refs) {
  const out = [];
  for (const ref of refs) {
    if (ref === undefined || ref === null || ref[0] === 'no') {
      continue;
    }
    if (ref[0] === 'join') {
      for (let i = 1; i < ref.length; i++) {
        out.push(ref[i]);
      }
    } else {
      out.push(ref);
    }
  }
  if (out.length === 0) {
    return NO;
  }
  return out.length === 1 ? out[0] : ['join', ...out];
}

function keyOf(ref) {
  return JSON.stringify(ref);
}

// ---- resolving imports -----------------------------------------------------------------------------

function isFile(file) {
  try {
    return fs.statSync(file).isFile();
  } catch (error) {
    return false;
  }
}

function resolveFile(base) {
  if (/\.(tsx?|jsx?)$/.test(base) && isFile(base)) {
    return base;
  }
  for (const ext of SOURCE_EXTENSIONS) {
    for (const platform of PLATFORMS) {
      if (isFile(base + platform + ext)) {
        return base + platform + ext;
      }
    }
  }
  for (const ext of SOURCE_EXTENSIONS) {
    for (const platform of PLATFORMS) {
      const index = nodePath.join(base, 'index' + platform + ext);
      if (isFile(index)) {
        return index;
      }
    }
  }
  return null;
}

function readJson(file) {
  try {
    const text = fs.readFileSync(file, 'utf8')
      .replace(/("(?:\\.|[^"\\])*")|\/\/[^\n]*|\/\*[\s\S]*?\*\//g, (match, string) => string || '')
      .replace(/,(\s*[}\]])/g, '$1');
    return JSON.parse(text);
  } catch (error) {
    return null;
  }
}

/** tsconfig `paths` (with `baseUrl`), following one `extends`: what an alias such as `@/state` points at. */
function aliasesOf(root) {
  const aliases = [];
  let file = nodePath.join(root, 'tsconfig.json');
  for (let depth = 0; depth < 3 && file !== null; depth++) {
    const config = readJson(file);
    if (config === null) {
      break;
    }
    const options = config.compilerOptions || {};
    const base = nodePath.resolve(nodePath.dirname(file), options.baseUrl || '.');
    for (const pattern of Object.keys(options.paths || {})) {
      aliases.push({pattern, targets: options.paths[pattern].map(target => nodePath.resolve(base, target))});
    }
    if (options.baseUrl !== undefined && aliases.length === 0) {
      aliases.push({pattern: '*', targets: [nodePath.join(base, '*')], weak: true});
    }
    file = typeof config.extends === 'string' && config.extends[0] === '.' ? nodePath.resolve(nodePath.dirname(file), config.extends) : null;
    if (file !== null && !file.endsWith('.json')) {
      file += '.json';
    }
  }
  return aliases;
}

const resolvers = new Map();

/** request -> app file, or null for a package (relative paths and tsconfig aliases are app files). */
function resolverFor(root) {
  let resolver = resolvers.get(root);
  if (resolver !== undefined) {
    return resolver;
  }
  const aliases = root !== null ? aliasesOf(root) : [];
  const cache = new Map();
  resolver = (fromFile, request) => {
    if (request[0] === '.') {
      // An app module even when it cannot be found (yet): never a package.
      const base = nodePath.resolve(nodePath.dirname(fromFile), request);
      return resolveFile(base) || base;
    }
    if (cache.has(request)) {
      return cache.get(request);
    }
    let found = null;
    for (const alias of aliases) {
      const star = alias.pattern.indexOf('*');
      const prefix = star === -1 ? alias.pattern : alias.pattern.slice(0, star);
      const suffix = star === -1 ? '' : alias.pattern.slice(star + 1);
      if (star === -1 ? request !== alias.pattern : !(request.startsWith(prefix) && request.endsWith(suffix))) {
        continue;
      }
      const middle = star === -1 ? '' : request.slice(prefix.length, request.length - suffix.length);
      for (const target of alias.targets) {
        found = resolveFile(target.replace('*', middle));
        if (found !== null) {
          break;
        }
      }
      if (found !== null) {
        break;
      }
    }
    cache.set(request, found);
    return found;
  };
  resolvers.set(root, resolver);
  return resolver;
}

// ---- summarising a file ------------------------------------------------------------------------------

function calleeName(node) {
  const callee = node.callee;
  if (callee == null) {
    return null;
  }
  if (callee.type === 'Identifier') {
    return callee.name;
  }
  if ((callee.type === 'MemberExpression' || callee.type === 'OptionalMemberExpression') && !callee.computed && callee.property.type === 'Identifier') {
    return callee.property.name;
  }
  return null;
}

function staticProperty(node) {
  if (!node.computed && node.property.type === 'Identifier') {
    return node.property.name;
  }
  if (node.computed && node.property.type === 'StringLiteral') {
    return node.property.value;
  }
  return null;
}

function containsJSX(path) {
  if (path.isJSXElement() || path.isJSXFragment()) {
    return true;
  }
  let found = false;
  path.traverse({
    'JSXElement|JSXFragment'(inner) {
      found = true;
      inner.stop();
    },
  });
  return found;
}

/** `sig.peek()` / `sig.subscribe(fn)`: a signal's own methods, which read without tracking. */
function isUntrackedMethod(path) {
  const property = path.node.computed ? null : path.node.property.name;
  return (property === 'peek' || property === 'subscribe') && path.parentPath.isCallExpression() && path.parent.callee === path.node;
}

function isWriteTarget(path) {
  const parent = path.parentPath;
  return (
    (parent.isAssignmentExpression() && parent.node.left === path.node) ||
    (parent.isUpdateExpression() && parent.node.argument === path.node) ||
    (parent.isUnaryExpression({operator: 'delete'}) && parent.node.argument === path.node)
  );
}

/** `x` holds a Reanimated shared value: a binding initialised by `useSharedValue(...)` and the like. */
function isSharedValue(path) {
  if (!path.isIdentifier()) {
    return false;
  }
  const binding = path.scope.getBinding(path.node.name);
  const init = binding !== undefined && binding.path.isVariableDeclarator() ? binding.path.node.init : null;
  return init != null && init.type === 'CallExpression' && SHARED_VALUE_FACTORIES.has(calleeName(init));
}

/** A function that does not run while the component renders: a handler prop, an effect, a callback hook, a timer. */
function runsOutsideRender(fn) {
  const parent = fn.parentPath;
  if (parent.isJSXExpressionContainer() && parent.parentPath.isJSXAttribute()) {
    const name = parent.parentPath.node.name.name;
    return typeof name === 'string' && (/^on[A-Z]/.test(name) || name === 'ref');
  }
  if (parent.isCallExpression() && parent.node.callee !== fn.node) {
    const name = calleeName(parent.node);
    if (name !== null && (NOT_RENDER_CALLBACKS.has(name) || WORKLET_CALLBACKS.has(name))) {
      return true;
    }
  }
  return hasDirective(fn, 'worklet') || isWidgetFunction(fn);
}

function hasDirective(fn, name) {
  const body = fn.node.body;
  return body.type === 'BlockStatement' && body.directives.some(d => d.value.value === name);
}

/** An expo-widgets `'widget'` function: compiled to its source text and run in the widget's own runtime, so left as written. */
function isWidgetFunction(fn) {
  return hasDirective(fn, 'widget');
}

/**
 * The factory of a `jest.mock(name, factory)` call, as babel-plugin-jest-hoist finds it: it may only reference its
 * own variables, so it is left as written.
 */
function isJestMockFactory(fn) {
  const call = fn.parentPath;
  if (!call.isCallExpression() || call.node.arguments[1] !== fn.node) {
    return false;
  }
  const callee = call.get('callee');
  return (
    callee.isMemberExpression() &&
    !callee.node.computed &&
    callee.node.property.name === 'mock' &&
    isJestReceiver(callee.get('object'))
  );
}

/** `jest`, `jest` from `@jest/globals` (named or through a namespace), or a chained call on one (`jest.unmock(a)`). */
function isJestReceiver(expr) {
  if (expr.isIdentifier({name: 'jest'}) && !expr.scope.hasBinding('jest')) {
    return true;
  }
  if (expr.referencesImport('@jest/globals', 'jest')) {
    return true;
  }
  if (
    expr.isMemberExpression() &&
    !expr.node.computed &&
    expr.node.property.name === 'jest' &&
    expr.get('object').referencesImport('@jest/globals', '*')
  ) {
    return true;
  }
  if (expr.isCallExpression()) {
    const callee = expr.get('callee');
    return callee.isMemberExpression() && !callee.node.computed && isJestReceiver(callee.get('object'));
  }
  return false;
}

/** A function passed as a prop (a render prop): it runs in the render of the component it is passed to. */
function isPropCallback(fn) {
  const parent = fn.parentPath;
  return parent.isJSXExpressionContainer() && parent.parentPath.isJSXAttribute();
}

/** Calls that wrap a component and return it: `memo(fn)`, `forwardRef(fn)`, `observer(fn)`. A hook is not one. */
function isWrapperCall(call) {
  const name = calleeName(call.node);
  return name !== null && !/^use[A-Z0-9]/.test(name) && !NOT_RENDER_CALLBACKS.has(name) && !WORKLET_CALLBACKS.has(name);
}

/** The name a function is known by: its own, or the variable (or default export) it is assigned to, through wrappers. */
function functionName(fn) {
  if (fn.node.id != null) {
    return fn.node.id.name;
  }
  let current = fn.parentPath;
  while (current.isCallExpression() && current.node.callee !== fn.node && isWrapperCall(current)) {
    current = current.parentPath;
  }
  if (current.isVariableDeclarator() && current.node.id.type === 'Identifier') {
    return current.node.id.name;
  }
  if (current.isExportDefaultDeclaration()) {
    return 'default';
  }
  return null;
}

function statementOf(fn) {
  let current = fn;
  while (current.parentPath !== null && !current.parentPath.isProgram() && !current.parentPath.isBlockStatement()) {
    if (current.parentPath.isFunction() && current.parentPath !== fn) {
      return null;
    }
    current = current.parentPath;
  }
  return current.parentPath !== null && current.parentPath.isProgram() ? current : null;
}

/**
 * The model of one file: its summary, and the ref of any expression in it (`refOf`), which the reactive feature asks
 * while it rewrites. Bindings and functions are looked up by identity, so the model stays valid while the file's JSX
 * is rewritten around them. `ignore`: the compiler's own helper (its calls are not reads).
 */
function createModel(program, file, options) {
  const t = options.types;
  const resolve = options.resolve;
  const imports = new Map(); // local -> {from: 'loom' | file | null, name}
  let usesLoom = false;
  let loomSource = null;
  for (const statement of program.node.body) {
    if (statement.type !== 'ImportDeclaration') {
      continue;
    }
    const source = statement.source.value;
    let from = null;
    if (SOURCES.has(source)) {
      from = 'loom';
      usesLoom = true;
      loomSource = loomSource || source;
    } else if (file !== null) {
      from = resolve(file, source);
    }
    for (const spec of statement.specifiers) {
      const name = spec.type === 'ImportNamespaceSpecifier' ? '*' : spec.type === 'ImportDefaultSpecifier' ? 'default' : spec.imported.name || spec.imported.value;
      imports.set(spec.local.name, {from, name, type: statement.importKind === 'type' || spec.importKind === 'type'});
    }
  }

  const fns = new Map(); // function node -> info
  const fnsById = new Map();
  const bindingRefs = new Map();
  const summary = {
    v: SUMMARY_VERSION,
    loom: usesLoom,
    locals: {},
    exports: {},
    star: [],
    fns: {},
    contexts: {},
    sites: [],
    escapes: [],
  };

  function importRef(name) {
    const imported = imports.get(name);
    if (imported.from === null || imported.from === 'loom' || imported.type) {
      return NO;
    }
    return imported.name === '*' ? ['ns', imported.from] : ['ext', imported.from, imported.name];
  }

  function loomImported(path) {
    // `signal` imported from Loom, or `Loom.signal` on a namespace import of it.
    if (path.isIdentifier()) {
      const binding = path.scope.getBinding(path.node.name);
      if (binding !== undefined && binding.kind === 'module') {
        const imported = imports.get(path.node.name);
        return imported !== undefined && imported.from === 'loom' && imported.name !== '*' && imported.name !== 'default' ? imported.name : null;
      }
      return null;
    }
    if (path.isMemberExpression() && !path.node.computed && path.get('object').isIdentifier()) {
      const imported = imports.get(path.node.object.name);
      const binding = path.scope.getBinding(path.node.object.name);
      if (binding !== undefined && binding.kind === 'module' && imported !== undefined && imported.from === 'loom') {
        return path.node.property.name;
      }
    }
    return null;
  }

  // ---- functions ----

  function register(fn) {
    let info = fns.get(fn.node);
    if (info !== undefined) {
      return info;
    }
    const name = functionName(fn);
    if (name === null || fn.parentPath.isClassBody() || fn.isClassMethod() || fn.isObjectMethod()) {
      fns.set(fn.node, null);
      return null;
    }
    const topLevel = statementOf(fn) !== null;
    let id = topLevel ? name : name + '@' + (fn.node.start != null ? fn.node.start : fns.size);
    if (fnsById.has(id)) {
      id = id + '@' + (fn.node.start != null ? fn.node.start : fns.size);
    }
    let kind = 'fn';
    if (/^use[A-Z0-9]/.test(name)) {
      kind = 'hook';
    } else if ((/^[A-Z]/.test(name) || name === 'default') && containsJSX(fn.get('body'))) {
      kind = 'component';
    }
    info = {id, name, kind, path: fn};
    fns.set(fn.node, info);
    fnsById.set(id, info);
    return info;
  }

  program.traverse({
    Function(fn) {
      register(fn);
    },
  });

  /** The function a wrapper-call or function expression initialises: `memo(function () {})`, `() => ...`. */
  function functionIn(path) {
    let current = path;
    while (current.isCallExpression() && isWrapperCall(current)) {
      const args = current.get('arguments');
      const inner = args.find(arg => arg.isFunction() || arg.isCallExpression());
      if (inner === undefined) {
        return null;
      }
      current = inner;
    }
    return current.isFunction() ? current : null;
  }

  // ---- refs ----

  function refOfBinding(binding) {
    if (bindingRefs.has(binding)) {
      return bindingRefs.get(binding);
    }
    bindingRefs.set(binding, NO); // a cycle reads as plain
    let ref = NO;
    const name = binding.identifier.name;
    if (binding.kind === 'module') {
      ref = imports.has(name) ? importRef(name) : NO;
    } else if (binding.kind === 'param') {
      ref = paramRef(binding);
    } else if (binding.scope.path.isProgram() && file !== null) {
      ref = ['local', file, name];
    } else {
      ref = localValue(binding);
    }
    bindingRefs.set(binding, ref);
    return ref;
  }

  /** The value a (non-parameter) binding holds. */
  function localValue(binding) {
    const path = binding.path;
    if (path.isFunctionDeclaration()) {
      const info = register(path);
      return info !== null && file !== null ? ['fn', file, info.id] : NO;
    }
    if (path.isVariableDeclarator()) {
      const init = path.get('init');
      if (init.node == null) {
        const loop = path.parentPath.parentPath;
        if (loop !== null && (loop.isForOfStatement() || loop.isForInStatement()) && loop.node.left === path.parent) {
          return exprRef(loop.get('right'));
        }
        return NO;
      }
      const fn = functionIn(init);
      if (fn !== null) {
        const info = register(fn);
        return info !== null && file !== null ? ['fn', file, info.id] : NO;
      }
      if (init.isCallExpression() && isCreateContext(init) && path.node.id.type === 'Identifier' && binding.scope.path.isProgram()) {
        return file !== null ? ['context', file, path.node.id.name] : NO;
      }
      return exprRef(init);
    }
    return NO;
  }

  function isCreateContext(call) {
    return calleeName(call.node) === 'createContext';
  }

  /** The prop key a destructured parameter binding sits under in the first-level pattern, or '*'. */
  function paramRef(binding) {
    // A parameter's binding path is the whole parameter (`{a, b: {c}}`), not the identifier in it.
    let path = binding.path;
    while (path.parentPath !== null && !path.parentPath.isFunction()) {
      path = path.parentPath;
    }
    let key = null;
    const param = path.node.type === 'AssignmentPattern' ? path.node.left : path.node;
    if (param.type === 'ObjectPattern') {
      for (const property of param.properties) {
        if (property.type === 'RestElement' && holds(property.argument, binding.identifier)) {
          key = '*';
        } else if (property.type === 'ObjectProperty' && holds(property.value, binding.identifier)) {
          key = property.computed ? null : property.key.name || property.key.value || null;
        }
      }
      if (key === null) {
        return NO;
      }
    }
    const fn = path.parentPath;
    if (fn === null || !fn.isFunction()) {
      return NO;
    }
    const index = fn.node.params.indexOf(path.node);
    const info = register(fn);
    if (info === null) {
      // A callback: `base.map(item => ...)` hands it elements of `base`; anything else hands it plain values.
      const call = fn.parentPath;
      if (call.isCallExpression() && call.node.arguments[0] === fn.node && index === 0 && call.get('callee').isMemberExpression()) {
        const method = calleeName(call.node);
        if (ELEMENT_CALLBACKS.has(method)) {
          return exprRef(call.get('callee.object'));
        }
      }
      if (call.isCallExpression() && call.node.arguments[0] === fn.node && index === 1 && calleeName(call.node) === 'reduce') {
        return exprRef(call.get('callee.object'));
      }
      return NO;
    }
    if (file === null) {
      return NO;
    }
    if (info.kind === 'component') {
      if (index !== 0) {
        return NO;
      }
      return ['prop', file, info.id, key === null ? '*' : key];
    }
    if (info.kind === 'hook') {
      return ['hparam', file, info.id, index];
    }
    return ['param', index];
  }

  function exprRef(path) {
    const node = path.node;
    if (node == null) {
      return NO;
    }
    switch (node.type) {
      case 'Identifier': {
        const binding = path.scope.getBinding(node.name);
        return binding !== undefined ? refOfBinding(binding) : NO;
      }
      case 'MemberExpression':
      case 'OptionalMemberExpression': {
        const property = staticProperty(node);
        if (property === 'value' && !node.computed) {
          return NO; // a signal's value is a plain value
        }
        const base = exprRef(path.get('object'));
        if (base[0] === 'prop' && base[3] === '*') {
          return property !== null ? ['prop', base[1], base[2], property] : NO;
        }
        if (base[0] === 'ns') {
          return property !== null ? ['ext', base[1], property] : NO;
        }
        if (base[0] === 'fn' || base[0] === 'context') {
          return NO;
        }
        return base; // a part of Loom state is Loom state
      }
      case 'CallExpression':
      case 'OptionalCallExpression':
        return callRef(path);
      case 'ConditionalExpression':
        return join([exprRef(path.get('consequent')), exprRef(path.get('alternate'))]);
      case 'LogicalExpression':
        return join([exprRef(path.get('left')), exprRef(path.get('right'))]);
      case 'SequenceExpression': {
        const expressions = path.get('expressions');
        return exprRef(expressions[expressions.length - 1]);
      }
      case 'AssignmentExpression':
        return exprRef(path.get('right'));
      case 'ParenthesizedExpression':
      case 'AwaitExpression':
      case 'TSAsExpression':
      case 'TSSatisfiesExpression':
      case 'TSNonNullExpression':
      case 'TSTypeAssertion':
      case 'TypeCastExpression':
        return exprRef(path.get('expression').node != null ? path.get('expression') : path.get('argument'));
      case 'ObjectExpression':
        return join(
          path.get('properties').map(property =>
            property.isObjectProperty() ? exprRef(property.get('value')) : property.isSpreadElement() ? exprRef(property.get('argument')) : NO,
          ),
        );
      case 'ArrayExpression':
        return join(path.get('elements').map(element => (element.node === null ? NO : element.isSpreadElement() ? exprRef(element.get('argument')) : exprRef(element))));
      case 'NewExpression':
        return pkg(argRefs(path));
      default:
        return NO;
    }
  }

  function argRefs(call) {
    return call.get('arguments').map(arg => (arg.isSpreadElement() ? exprRef(arg.get('argument')) : arg.isFunction() ? returnsOf(arg) : exprRef(arg)));
  }

  function pkg(args) {
    const joined = join(args);
    return joined[0] === 'no' ? NO : ['pkg', joined];
  }

  function returnsOf(fn) {
    const body = fn.get('body');
    if (!body.isBlockStatement()) {
      return exprRef(body);
    }
    const refs = [];
    body.traverse({
      Function(inner) {
        inner.skip();
      },
      ReturnStatement(statement) {
        if (statement.node.argument != null) {
          refs.push(exprRef(statement.get('argument')));
        }
      },
    });
    return join(refs);
  }

  function isAppRef(ref) {
    return ref[0] === 'fn' || ref[0] === 'local' || ref[0] === 'ext';
  }

  function callRef(path) {
    const callee = path.get('callee');
    const loomName = loomImported(callee);
    if (loomName !== null) {
      return FACTORIES[loomName] !== undefined ? ['loom', FACTORIES[loomName]] : NO;
    }
    const name = calleeName(path.node);
    if (name === 'useContext' || name === 'use') {
      const arg = path.get('arguments')[0];
      return arg !== undefined ? ['ctx', exprRef(arg)] : NO;
    }
    if (name === 'useMemo' || name === 'useState' || name === 'useRef') {
      const arg = path.get('arguments')[0];
      if (arg === undefined) {
        return NO;
      }
      return arg.isFunction() ? returnsOf(arg) : exprRef(arg);
    }
    if (callee.isMemberExpression() || callee.isOptionalMemberExpression()) {
      const object = callee.get('object');
      if (object.isIdentifier() && path.scope.getBinding(object.node.name) === undefined && GLOBAL_OBJECTS.has(object.node.name)) {
        return pkg(argRefs(path));
      }
      if (options.ignore !== undefined && object.isIdentifier() && object.node.name === options.ignore()) {
        return path.node.arguments.length > 0 ? exprRef(path.get('arguments')[0]) : NO; // `_loomR.read(x)`
      }
      const base = exprRef(object);
      if (base[0] === 'ns') {
        const property = staticProperty(callee.node);
        return property !== null ? ['call', ['ext', base[1], property], argRefs(path)] : NO;
      }
      if (base[0] === 'prop' && base[3] === '*') {
        return NO; // a function prop: a render prop returns elements
      }
      return base[0] === 'fn' || base[0] === 'context' ? NO : base; // a method of Loom state returns parts of it
    }
    const ref = exprRef(callee);
    if (isAppRef(ref)) {
      return ['call', ref, argRefs(path)];
    }
    // A wrapper around a component returns the component: `memo(Row)`.
    const args = path.get('arguments');
    const wrapped = args.find(arg => arg.isIdentifier() && /^[A-Z]/.test(arg.node.name));
    if (wrapped !== undefined && isWrapperCall(path)) {
      return exprRef(wrapped);
    }
    return pkg(argRefs(path));
  }

  // ---- render reads of a function ----

  function isPropsObject(ref) {
    return ref[0] === 'prop' && ref[3] === '*';
  }

  const REACT_INITIAL = {useState: 0, useRef: 0, useReducer: 1};

  /** The index of the initial-value argument of a state hook call, or -1: Loom's `useLoomSignal`, React's `useState`, `useRef`, `useReducer`. */
  function initialArgument(call) {
    const callee = call.get('callee');
    if (loomImported(callee) === 'useLoomSignal') {
      return 0;
    }
    if (callee.isIdentifier()) {
      const binding = call.scope.getBinding(callee.node.name);
      if (binding !== undefined && binding.kind === 'module' && binding.path.isImportSpecifier() && binding.path.parent.source.value === 'react') {
        const name = binding.path.node.imported.name || binding.path.node.imported.value;
        return Object.prototype.hasOwnProperty.call(REACT_INITIAL, name) ? REACT_INITIAL[name] : -1;
      }
    }
    return -1;
  }

  /**
   * Whether `path` is inside the initial value of a state hook (`useLoomSignal`, `useState`, `useRef`, `useReducer`): it is
   * read once, so a change to what it reads renders nothing and needs no subscription.
   */
  function inInitialValue(path) {
    for (let at = path; at.parentPath !== null && !at.isFunction(); at = at.parentPath) {
      const parent = at.parentPath;
      if (parent.isCallExpression() && at.listKey === 'arguments' && at.key === initialArgument(parent)) {
        return true;
      }
    }
    return false;
  }

  /** What a function's render reads, the app functions it calls, with `node` for each read (for reports). */
  function collect(fn) {
    const reads = [];
    const weak = [];
    const calls = [];
    const own = fns.get(fn.node);
    const add = (list, ref, node) => {
      if (ref[0] !== 'no' && !isPropsObject(ref) && ref[0] !== 'fn' && ref[0] !== 'context' && ref[0] !== 'ns') {
        list.push({ref, node});
      }
    };
    const visit = (list, root) => ({
      Function(inner) {
        const info = fns.get(inner.node);
        if ((info !== null && info !== undefined && info !== own) || runsOutsideRender(inner)) {
          inner.skip();
          return;
        }
        if (list === reads && isPropCallback(inner)) {
          // A render prop runs in the render of the component it goes to: only a certain read is counted here.
          inner.traverse(visit(weak, inner));
          inner.skip();
        }
      },
      'MemberExpression|OptionalMemberExpression'(member) {
        if (isWriteTarget(member) || isUntrackedMethod(member) || inInitialValue(member)) {
          return;
        }
        const object = member.get('object');
        const base = exprRef(object);
        if (!member.node.computed && member.node.property.name === 'value') {
          if (isSharedValue(object)) {
            return;
          }
          add(list, usesLoom ? join([base, DOUBT]) : base, member.node);
          return;
        }
        add(list, base, member.node);
      },
      VariableDeclarator(declarator) {
        if (declarator.node.id.type !== 'Identifier' && declarator.node.init != null) {
          add(list, exprRef(declarator.get('init')), declarator.node.init);
        }
      },
      'SpreadElement|JSXSpreadAttribute'(spread) {
        if (spread.isJSXSpreadAttribute() && isAppElement(spread.parentPath)) {
          return; // forwarded props: a site of the element (spreading a store into an app component reads it too)
        }
        add(list, exprRef(spread.get('argument')), spread.node);
      },
      'ForOfStatement|ForInStatement'(loop) {
        add(list, exprRef(loop.get('right')), loop.node.right);
      },
      CallExpression(call) {
        const callee = call.get('callee');
        if (inInitialValue(call)) {
          return;
        }
        if (loomImported(callee) !== null) {
          return;
        }
        if (callee.isMemberExpression() && options.ignore !== undefined && callee.get('object').isIdentifier() && callee.node.object.name === options.ignore()) {
          if (staticProperty(callee.node) === 'snapshot') {
            add(list, exprRef(call.get('arguments')[0]), call.node); // a snapshot reads the whole part
          }
          return;
        }
        const name = calleeName(call.node);
        let ref = callee.isIdentifier() ? exprRef(callee) : NO;
        if ((callee.isMemberExpression() || callee.isOptionalMemberExpression()) && exprRef(callee.get('object'))[0] === 'ns') {
          ref = ['ext', exprRef(callee.get('object'))[1], staticProperty(callee.node)];
        }
        if (isAppRef(ref)) {
          calls.push({ref, args: argRefs(call), node: call.node});
          return;
        }
        if (name !== null && /^use[A-Z0-9]/.test(name)) {
          return; // a library hook holds what it is given; it does not read it in this render
        }
        if (isWrapperCall(call) && call.node.arguments.some(arg => arg.type === 'Identifier' && /^[A-Z]/.test(arg.name))) {
          return;
        }
        for (const arg of call.get('arguments')) {
          if (!arg.isFunction()) {
            add(list, arg.isSpreadElement() ? exprRef(arg.get('argument')) : exprRef(arg), arg.node);
          }
        }
      },
      JSXOpeningElement(opening) {
        if (!isLibraryElement(opening.parentPath)) {
          return;
        }
        const signalProps = signalPropsOf(opening);
        for (const attribute of opening.get('attributes')) {
          if (!attribute.isJSXAttribute() || !attribute.get('value').isJSXExpressionContainer()) {
            continue;
          }
          const name = attribute.node.name.name;
          if (signalProps !== null && signalProps.has(name)) {
            continue; // the component takes the signal itself and is not rendered for it
          }
          const expression = attribute.get('value.expression');
          if (typeof name !== 'string' || /^on[A-Z]/.test(name) || name === 'ref' || name === 'key' || expression.isFunction() || expression.isJSXEmptyExpression()) {
            continue;
          }
          add(list, exprRef(expression), expression.node); // what a library is given, it reads
        }
      },
    });
    const body = fn.get('body');
    if (body.isMemberExpression() || body.isOptionalMemberExpression()) {
      // `() => app.title`: the body itself is a read
      const base = exprRef(body.get('object'));
      add(reads, !body.node.computed && body.node.property.name === 'value' ? (usesLoom ? join([base, DOUBT]) : base) : base, body.node);
    }
    body.traverse(visit(reads, body));
    if (own !== null && own !== undefined && own.kind === 'component') {
      // `function Card({user: {name}})`: destructuring a prop reads it.
      const first = fn.get('params')[0];
      if (first !== undefined && first.isObjectPattern()) {
        for (const property of first.get('properties')) {
          if (property.isObjectProperty() && (property.get('value').isObjectPattern() || property.get('value').isArrayPattern())) {
            const key = property.node.computed ? null : property.node.key.name || property.node.key.value;
            if (key != null && file !== null) {
              add(reads, ['prop', file, own.id, key], property.node);
            }
          }
        }
      }
    }
    return {reads, weak, calls};
  }

  // ---- elements ----

  function tagBinding(opening) {
    let name = opening.node.name;
    while (name.type === 'JSXMemberExpression') {
      name = name.object;
    }
    if (name.type !== 'JSXIdentifier') {
      return null;
    }
    return opening.scope.getBinding(name.name) || null;
  }

  /** `View` / `Text` of react-native, or Loom's `LoomShell`: what the compiler binds signals to. */
  function hostOf(element) {
    const opening = element.isJSXOpeningElement() ? element : element.get('openingElement');
    const name = opening.node.name;
    if (name.type !== 'JSXIdentifier') {
      return null;
    }
    const binding = opening.scope.getBinding(name.name);
    if (binding === undefined || binding.kind !== 'module' || !binding.path.isImportSpecifier()) {
      return null;
    }
    const imported = binding.path.node.imported.name || binding.path.node.imported.value;
    const source = binding.path.parent.source.value;
    if (SOURCES.has(source) && imported === 'LoomShell') {
      return 'View'; // a View that passes its props through
    }
    return source === 'react-native' && (imported === 'View' || imported === 'Text') ? imported : null;
  }

  /**
   * The props of a react-native component other than `View` and `Text` that take a signal itself: the
   * component's Loom override sends a write to native with no render (`TextInput` `value` and `selection`,
   * `Switch` `value`).
   * Null for any other element.
   */
  function signalPropsOf(element) {
    const opening = element.isJSXOpeningElement() ? element : element.get('openingElement');
    const name = opening.node.name;
    if (name.type !== 'JSXIdentifier') {
      return null;
    }
    const binding = opening.scope.getBinding(name.name);
    if (binding === undefined || binding.kind !== 'module' || !binding.path.isImportSpecifier()) {
      return null;
    }
    if (binding.path.parent.source.value !== 'react-native') {
      return null;
    }
    const imported = binding.path.node.imported.name || binding.path.node.imported.value;
    return imported === 'TextInput' ? SIGNAL_TEXT_INPUT_PROPS : imported === 'Switch' ? SIGNAL_VALUE_PROPS : null;
  }

  /** An element of a component imported from a package (not the app, not Loom, not a bound View or Text). */
  function isLibraryElement(element) {
    const opening = element.isJSXOpeningElement() ? element : element.get('openingElement');
    const binding = tagBinding(opening);
    if (binding === null || binding.kind !== 'module' || hostOf(opening) !== null) {
      return false;
    }
    const imported = imports.get(binding.identifier.name);
    return imported !== undefined && imported.from === null;
  }

  function isAppElement(element) {
    const opening = element.isJSXOpeningElement() ? element : element.get('openingElement');
    const binding = tagBinding(opening);
    if (binding === null) {
      return false;
    }
    if (binding.kind === 'module') {
      const imported = imports.get(binding.identifier.name);
      return imported !== undefined && imported.from !== null && imported.from !== 'loom';
    }
    return true;
  }

  function tagRef(opening) {
    const name = opening.node.name;
    if (name.type === 'JSXIdentifier') {
      if (!/^[A-Z]/.test(name.name)) {
        return null;
      }
      const binding = opening.scope.getBinding(name.name);
      return binding !== undefined ? {ref: refOfBinding(binding), provider: false} : null;
    }
    if (name.type === 'JSXMemberExpression' && name.object.type === 'JSXIdentifier') {
      const binding = opening.scope.getBinding(name.object.name);
      if (binding === undefined) {
        return null;
      }
      const base = refOfBinding(binding);
      if (name.property.name === 'Provider') {
        return {ref: base, provider: true};
      }
      return base[0] === 'ns' ? {ref: ['ext', base[1], name.property.name], provider: false} : null;
    }
    return null;
  }

  // ---- the summary ----

  if (file !== null) {
    for (const name of Object.keys(program.scope.bindings)) {
      const binding = program.scope.bindings[name];
      const value = binding.kind === 'module' ? refOfBinding(binding) : localValue(binding);
      if (value[0] !== 'no') {
        summary.locals[name] = value;
      }
      if (value[0] === 'context' && binding.path.isVariableDeclarator()) {
        const arg = binding.path.get('init.arguments')[0];
        summary.contexts[name] = arg !== undefined ? exprRef(arg) : NO;
      }
      // A component used as a value in app code: callers the index cannot see.
      if (/^[A-Z]/.test(name)) {
        for (const reference of binding.referencePaths) {
          if (escapes(reference)) {
            summary.escapes.push(refOfBinding(binding));
            break;
          }
        }
      }
    }
  }

  function escapes(reference) {
    const parent = reference.parentPath;
    if (parent === null || parent.isJSXOpeningElement() || parent.isJSXClosingElement() || parent.isJSXMemberExpression()) {
      return false;
    }
    if (reference.isJSXIdentifier() || parent.isExportSpecifier() || parent.isExportDefaultDeclaration()) {
      return false;
    }
    if (parent.isVariableDeclarator() || parent.isMemberExpression()) {
      return false; // an alias is followed; `Row.displayName = ...` is not a use
    }
    if (parent.isCallExpression()) {
      if (parent.node.callee === reference.node) {
        return false;
      }
      const ref = exprRef(parent.get('callee'));
      return isAppRef(ref); // handed to an app function; a library (memo, a navigator) calls it with plain values
    }
    if (parent.isJSXExpressionContainer()) {
      const element = parent.parentPath.parentPath; // attribute -> opening element
      return element !== null && element.isJSXOpeningElement() && isAppElement(element);
    }
    return parent.isObjectProperty() || parent.isArrayExpression() || parent.isAssignmentExpression();
  }

  program.traverse({
    JSXOpeningElement(opening) {
      const tag = tagRef(opening);
      if (tag === null || tag.ref[0] === 'no') {
        return;
      }
      const props = {};
      let forward = null;
      let any = false;
      for (const attribute of opening.get('attributes')) {
        if (attribute.isJSXSpreadAttribute()) {
          const ref = exprRef(attribute.get('argument'));
          if (isPropsObject(ref)) {
            forward = [ref[1], ref[2]];
          }
          continue;
        }
        const value = attribute.get('value');
        if (!value.isJSXExpressionContainer() || value.get('expression').isJSXEmptyExpression() || value.get('expression').isFunction()) {
          continue;
        }
        const name = attribute.node.name.name;
        if (typeof name !== 'string') {
          continue;
        }
        const ref = exprRef(value.get('expression'));
        if (ref[0] !== 'no') {
          props[name] = ref;
          any = true;
        }
      }
      if (any || forward !== null) {
        summary.sites.push(forward !== null ? [tag.ref, props, forward] : [tag.ref, props]);
      }
    },
  });

  if (file !== null) {
    for (const statement of program.get('body')) {
      if (statement.isExportNamedDeclaration()) {
        const source = statement.node.source;
        const from = source != null ? (SOURCES.has(source.value) ? null : resolve(file, source.value)) : undefined;
        if (statement.node.declaration != null) {
          const declaration = statement.node.declaration;
          if (declaration.type === 'VariableDeclaration') {
            for (const declarator of declaration.declarations) {
              for (const id of Object.keys(t.getBindingIdentifiers(declarator.id))) {
                summary.exports[id] = ['local', file, id];
              }
            }
          } else if (declaration.id != null) {
            summary.exports[declaration.id.name] = ['local', file, declaration.id.name];
          }
        }
        for (const spec of statement.node.specifiers) {
          const exported = spec.exported.name || spec.exported.value;
          if (from === undefined) {
            summary.exports[exported] = ['local', file, spec.local.name];
          } else if (from === null) {
            summary.exports[exported] = NO;
          } else if (spec.type === 'ExportNamespaceSpecifier') {
            summary.exports[exported] = ['ns', from];
          } else {
            summary.exports[exported] = ['ext', from, spec.local.name || spec.local.value];
          }
        }
      } else if (statement.isExportAllDeclaration()) {
        const from = SOURCES.has(statement.node.source.value) ? null : resolve(file, statement.node.source.value);
        if (from !== null) {
          summary.star.push(from);
        }
      } else if (statement.isExportDefaultDeclaration()) {
        const declaration = statement.get('declaration');
        if ((declaration.isFunctionDeclaration() || declaration.isClassDeclaration()) && declaration.node.id != null) {
          summary.exports.default = ['local', file, declaration.node.id.name];
        } else {
          const fn = declaration.isFunction() ? declaration : declaration.isExpression() ? functionIn(declaration) : null;
          const info = fn !== null ? register(fn) : null;
          summary.exports.default = info !== null ? ['fn', file, info.id] : declaration.isExpression() ? exprRef(declaration) : NO;
        }
      }
    }
    for (const [, info] of fns) {
      if (info === null) {
        continue;
      }
      const found = collect(info.path);
      summary.fns[info.id] = {
        kind: info.kind,
        reads: dedupe(found.reads.map(read => read.ref)),
        weak: dedupe(found.weak.map(read => read.ref)),
        calls: found.calls.map(call => [call.ref, call.args]),
        returns: returnsOf(info.path),
      };
    }
  }

  return {
    summary,
    usesLoom,
    loomSource,
    refOf: exprRef,
    collect,
    fnInfo: fn => fns.get(fn.node) || register(fn),
    isLibraryElement,
    hostOf,
    signalPropsOf,
    loomImported,
  };
}

/** Whether a pattern binds `identifier`. */
function holds(node, identifier) {
  if (node == null) {
    return false;
  }
  switch (node.type) {
    case 'Identifier':
      return node === identifier;
    case 'ObjectPattern':
      return node.properties.some(property => holds(property.type === 'RestElement' ? property.argument : property.value, identifier));
    case 'ArrayPattern':
      return node.elements.some(element => holds(element, identifier));
    case 'AssignmentPattern':
      return holds(node.left, identifier);
    case 'RestElement':
      return holds(node.argument, identifier);
    default:
      return false;
  }
}

function dedupe(refs) {
  const seen = new Set();
  const out = [];
  for (const ref of refs) {
    const key = keyOf(ref);
    if (!seen.has(key)) {
      seen.add(key);
      out.push(ref);
    }
  }
  return out;
}

// ---- parsing files the compiler is not compiling ------------------------------------------------------

let parser = null;
let traverse = null;
let types = null;

function parseFile(file) {
  if (parser === null) {
    // Through @babel/core, which every app that runs this plugin has: its own parser, traverse and types.
    const core = nodePath.dirname(require.resolve('@babel/core/package.json'));
    const load = name => require(require.resolve(name, {paths: [core]}));
    parser = load('@babel/parser');
    traverse = load('@babel/traverse').default;
    types = load('@babel/types');
  }
  const source = fs.readFileSync(file, 'utf8');
  const plugins = /\.tsx$/.test(file) ? ['typescript', 'jsx'] : /\.ts$/.test(file) ? ['typescript'] : ['jsx', 'flow'];
  const ast = parser.parse(source, {sourceType: 'module', plugins: [...plugins, 'decorators-legacy', 'classProperties'], errorRecovery: true});
  let program = null;
  traverse(ast, {
    Program(path) {
      program = path;
      path.stop();
    },
  });
  return program;
}

/** The summary of a file on disk (null if it cannot be parsed). */
function summarizeFile(file, root) {
  let program;
  try {
    program = parseFile(file);
  } catch (error) {
    return null;
  }
  if (program === null) {
    return null;
  }
  try {
    return createModel(program, file, {types, resolve: resolverFor(root)}).summary;
  } catch (error) {
    return null;
  }
}

// ---- solving ----------------------------------------------------------------------------------------------

/**
 * Answers what refs hold. `summaryOf(file)`: a file's summary (null if none). `nodes`: the joined values of props,
 * hook parameters and contexts, from the project index; `sources` adds sites on top (a file's fresh summary), solved
 * to a fixed point with the rest held.
 */
function createSolver(summaryOf, base) {
  const held = base || {nodes: new Map(), escaped: new Set(), forwards: new Map()};
  const table = new Map(); // on top of held.nodes
  const escaped = new Set();
  const forwards = new Map(); // 'file|id' -> [[file, id], ...] (props forwarded from)
  let memo = new Map();
  // What `value` gives with an argument list, and what `readsValue` gives, by ref or function and then by the argument
  // values (`argsKey`). Without them a helper's result is worked out again for every path that reaches it, which grows
  // exponentially with how many helpers each helper calls.
  let argsMemo = new Map();
  let readsMemo = new Map();
  // Evaluations in progress, for the two tables above: a call that comes back to one of them (recursion) reads no
  // Loom state from it. `lowestRead` is the outermost one the current evaluation came back to: an evaluation that came
  // back to one outside itself depends on a result not known yet, so it is not kept.
  let evaluating = 0;
  let lowestRead = Infinity;

  /** The arguments of a call as a key: null (none), every argument Loom state (`ALL_LOOM` in flowIndex.js), or each one. */
  function argsKey(env) {
    if (env === null) {
      return 'none';
    }
    if (env.length === 0 && env[0] === LOOM) {
      return 'all';
    }
    return Array.prototype.join.call(env, ',');
  }

  function remembered(table, owner, key, compute) {
    let byKey = table.get(owner);
    if (byKey === undefined) {
      byKey = new Map();
      table.set(owner, byKey);
    }
    const entry = byKey.get(key);
    if (entry !== undefined) {
      if (entry.level < 0) {
        return entry.result;
      }
      lowestRead = Math.min(lowestRead, entry.level); // a recursive call: the evaluation in progress reads nothing more
      return NONE;
    }
    const level = evaluating++;
    const mine = {level, result: NONE};
    byKey.set(key, mine);
    const outer = lowestRead;
    lowestRead = Infinity;
    let result;
    try {
      result = compute();
    } finally {
      evaluating--;
    }
    const dependsAbove = lowestRead < level;
    if (dependsAbove) {
      byKey.delete(key); // depends on an evaluation still in progress above it
    } else {
      mine.level = -1;
      mine.result = result;
    }
    lowestRead = Math.min(outer, dependsAbove ? lowestRead : Infinity);
    return result;
  }

  function exportRef(file, name, depth) {
    const summary = summaryOf(file);
    if (summary === null || depth > 20) {
      return null;
    }
    if (Object.prototype.hasOwnProperty.call(summary.exports, name)) {
      return summary.exports[name];
    }
    if (name !== 'default') {
      for (const star of summary.star) {
        const found = exportRef(star, name, depth + 1);
        if (found !== null) {
          return found;
        }
      }
    }
    return null;
  }

  function canon(ref, depth = 0) {
    if (ref === null || depth > 30) {
      return null;
    }
    switch (ref[0]) {
      case 'local': {
        const summary = summaryOf(ref[1]);
        const next = summary !== null ? summary.locals[ref[2]] : undefined;
        return next !== undefined ? canon(next, depth + 1) : null;
      }
      case 'ext':
        return canon(exportRef(ref[1], ref[2], 0), depth + 1);
      case 'fn':
      case 'context':
        return ref;
      default:
        return null;
    }
  }

  function fnOf(ref) {
    const summary = summaryOf(ref[1]);
    return summary !== null && summary.fns[ref[2]] !== undefined ? summary.fns[ref[2]] : null;
  }

  function nodeValue(key) {
    return Math.max(table.get(key) || NONE, held.nodes.get(key) || NONE);
  }

  function forwardsOf(key) {
    const own = forwards.get(key);
    const kept = held.forwards.get(key);
    return own === undefined ? kept : kept === undefined ? own : own.concat(kept);
  }

  function propValue(file, id, name, depth) {
    const key = file + '|' + id;
    let value = Math.max(nodeValue('prop|' + key + '|' + name), escaped.has(key) || held.escaped.has(key) ? MAYBE : NONE);
    const from = forwardsOf(key);
    if (from !== undefined && depth < 10) {
      for (const [f, i] of from) {
        value = Math.max(value, propValue(f, i, name, depth + 1));
      }
    }
    return value;
  }

  function value(ref, env, depth = 0) {
    if (ref === undefined || ref === null || depth > 25) {
      return NONE;
    }
    if (env !== null) {
      return remembered(argsMemo, ref, argsKey(env), () => valueOf(ref, env, depth));
    }
    return valueOf(ref, env, depth);
  }

  function valueOf(ref, env, depth) {
    const memoable = env === null;
    if (memoable && memo.has(ref)) {
      return memo.get(ref);
    }
    let result = NONE;
    switch (ref[0]) {
      case 'no':
        break;
      case 'doubt':
        result = MAYBE;
        break;
      case 'loom':
        result = LOOM;
        break;
      case 'local': {
        const summary = summaryOf(ref[1]);
        const next = summary !== null ? summary.locals[ref[2]] : undefined;
        result = next !== undefined ? value(next, null, depth + 1) : NONE;
        break;
      }
      case 'ext': {
        const next = exportRef(ref[1], ref[2], 0);
        result = next !== null ? value(next, null, depth + 1) : NONE;
        break;
      }
      case 'prop':
        result = propValue(ref[1], ref[2], ref[3], 0);
        break;
      case 'hparam':
        result = nodeValue('hparam|' + ref[1] + '|' + ref[2] + '|' + ref[3]);
        break;
      case 'param':
        result = env !== null && env[ref[1]] !== undefined ? env[ref[1]] : NONE;
        break;
      case 'ctx': {
        const context = canon(ref[1]);
        result = context !== null && context[0] === 'context' ? nodeValue('ctx|' + context[1] + '|' + context[2]) : NONE;
        break;
      }
      case 'call': {
        const target = canon(ref[1]);
        const fn = target !== null && target[0] === 'fn' ? fnOf(target) : null;
        if (fn === null) {
          result = ref[2].some(arg => value(arg, env, depth + 1) > NONE) ? MAYBE : NONE;
        } else if (fn.kind !== 'component') {
          const args = fn.kind === 'fn' ? ref[2].map(arg => value(arg, env, depth + 1)) : null;
          result = value(fn.returns, args, depth + 1);
        }
        break;
      }
      case 'pkg':
        result = value(ref[1], env, depth + 1) > NONE ? MAYBE : NONE;
        break;
      case 'join':
        for (let i = 1; i < ref.length && result < LOOM; i++) {
          result = Math.max(result, value(ref[i], env, depth + 1));
        }
        break;
      default:
        break;
    }
    if (memoable) {
      memo.set(ref, result);
    }
    return result;
  }

  /** What a function's render reads: the strongest of its reads, its certain render-prop reads, and its helpers'. */
  function readsValue(fn, env, depth = 0) {
    if (fn === null || depth > 15) {
      return NONE;
    }
    return remembered(readsMemo, fn, argsKey(env), () => readsOf(fn, env, depth));
  }

  function readsOf(fn, env, depth) {
    let result = NONE;
    for (const ref of fn.reads) {
      result = Math.max(result, value(ref, env, depth));
    }
    for (const ref of fn.weak) {
      if (value(ref, env, depth) === LOOM) {
        result = LOOM;
      }
    }
    for (const [callee, args] of fn.calls) {
      if (result === LOOM) {
        break;
      }
      result = Math.max(result, callValue(callee, args.map(arg => value(arg, env, depth)), depth));
    }
    return result;
  }

  /** A call in render: a helper reads what it reads (its parameters are the arguments); a hook tracks itself. */
  function callValue(callee, args, depth = 0) {
    const target = canon(callee);
    const fn = target !== null && target[0] === 'fn' ? fnOf(target) : null;
    if (fn === null || fn.kind !== 'fn') {
      return NONE;
    }
    return readsValue(fn, args, depth + 1);
  }

  /** The sites of a summary: what each one adds to which node. */
  function sourcesOf(file, summary, add) {
    for (const site of summary.sites) {
      const target = canon(site[0]);
      if (target === null) {
        continue;
      }
      if (target[0] === 'fn') {
        for (const name of Object.keys(site[1])) {
          add('prop|' + target[1] + '|' + target[2] + '|' + name, site[1][name]);
          add('prop|' + target[1] + '|' + target[2] + '|*', site[1][name]);
        }
        if (site[2] !== undefined) {
          const key = target[1] + '|' + target[2];
          const list = forwards.get(key) || [];
          if (!list.some(([f, i]) => f === site[2][0] && i === site[2][1])) {
            list.push(site[2]);
          }
          forwards.set(key, list);
        }
      } else if (target[0] === 'context' && site[1].value !== undefined) {
        add('ctx|' + target[1] + '|' + target[2], site[1].value);
      }
    }
    for (const id of Object.keys(summary.fns)) {
      for (const [callee, args] of summary.fns[id].calls) {
        const target = canon(callee);
        const fn = target !== null && target[0] === 'fn' ? fnOf(target) : null;
        if (fn !== null && fn.kind === 'hook') {
          args.forEach((arg, i) => add('hparam|' + target[1] + '|' + target[2] + '|' + i, arg));
        }
      }
    }
    for (const name of Object.keys(summary.contexts)) {
      add('ctx|' + file + '|' + name, summary.contexts[name]);
    }
    for (const ref of summary.escapes) {
      const target = canon(ref);
      if (target !== null && target[0] === 'fn') {
        escaped.add(target[1] + '|' + target[2]);
      }
    }
  }

  /** Joins the sites of `files` into the table, to a fixed point. Values only grow. */
  function solve(files) {
    const sources = new Map();
    const add = (key, ref) => {
      let list = sources.get(key);
      if (list === undefined) {
        list = [];
        sources.set(key, list);
      }
      list.push(ref);
    };
    for (const file of files) {
      const summary = summaryOf(file);
      if (summary !== null) {
        sourcesOf(file, summary, add);
      }
    }
    for (let pass = 0; pass < 50; pass++) {
      let changed = false;
      memo = new Map();
      argsMemo = new Map();
      readsMemo = new Map();
      for (const [key, refs] of sources) {
        const current = nodeValue(key);
        if (current === LOOM) {
          continue;
        }
        let next = current;
        for (const ref of refs) {
          next = Math.max(next, value(ref, null));
          if (next === LOOM) {
            break;
          }
        }
        if (next > current) {
          table.set(key, next);
          changed = true;
        }
      }
      if (!changed) {
        break;
      }
    }
    memo = new Map();
    argsMemo = new Map();
    readsMemo = new Map();
    return sources;
  }

  /** `signal` / `store` when a ref is certainly one (through locals and exports), else null. */
  function kindOf(ref, depth = 0) {
    if (ref === null || ref === undefined || depth > 20) {
      return null;
    }
    if (ref[0] === 'loom') {
      return ref[1] || null;
    }
    if (ref[0] === 'local') {
      const summary = summaryOf(ref[1]);
      return summary !== null && summary.locals[ref[2]] !== undefined ? kindOf(summary.locals[ref[2]], depth + 1) : null;
    }
    if (ref[0] === 'ext') {
      return kindOf(exportRef(ref[1], ref[2], 0), depth + 1);
    }
    return null;
  }

  return {
    value: (ref, env) => value(ref, env === undefined ? null : env),
    readsValue: (fn, env) => readsValue(fn, env === undefined ? null : env),
    nodeValue,
    heldValue: key => held.nodes.get(key) || NONE,
    callValue: (callee, args) => callValue(callee, args.map(arg => value(arg, null))),
    kindOf,
    canon,
    fnOf,
    solve,
    table,
    escaped,
    forwards,
    reset() {
      memo = new Map();
      argsMemo = new Map();
      readsMemo = new Map();
    },
  };
}

module.exports = {
  SUMMARY_VERSION,
  SOURCES,
  FACTORIES,
  NONE,
  MAYBE,
  LOOM,
  NO,
  createModel,
  createSolver,
  summarizeFile,
  resolverFor,
  runsOutsideRender,
  isWidgetFunction,
  isJestMockFactory,
  isSharedValue,
  isWriteTarget,
  isUntrackedMethod,
  isWrapperCall,
  functionName,
  calleeName,
  containsJSX,
  keyOf,
};
