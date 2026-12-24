'use strict';

/**
 * The `listBind` feature: it proves how a component's props reach its host views, so a LoomList
 * cell rendered once with one item can show any other item natively (src/Libraries/Lists/LoomListBind.js).
 *
 * For every function that returns JSX and takes its props as a destructured object (or `props`), each use of a prop is
 * one of:
 *   - a host binding: a prop, a style key or the text of a `View` / `Text` from react-native, written as a program
 *     over the prop (paths, literals, `?:`, `&&`, `||`, `??`, comparisons, arithmetic, template literals, pure string
 *     and number methods);
 *   - provenance for a child component: a prop of another component, written as a program the child resolves against;
 *   - a visibility: `cond && <El/>` and `cond ? <A/> : <B/>` render every branch and bind each one's display;
 *   - free: inside a handler, an effect or a hook's dependency list (a cell renders again with its current item when
 *     the list comes to rest, so these see the item on screen);
 *   - anything else (control flow, an unknown call, a custom hook's argument, `useMemo`): the prop is not bindable,
 *     with the reason. A cell that gets item data into such a prop renders in values mode.
 * The function gets `fn.loomBindable = {prop: true | reason}`; host elements get a `loomBind` prop, components a
 * `loomProps` prop, both `undefined` outside a list (`_lp` is the provenance the function itself received).
 *
 * `useLoomSignal` and `useLoomComputed` get a call-site id (`loomId`), the initial value as a program (`loomInit`) and,
 * for a computed value the compiler can translate, its program (`loomProgram`): inside a cell they are per item.
 */
const RUNTIME = '@react-native-loom/list/runtime';
const SIGNAL_HOOKS = new Set(['useLoomSignal', 'useLoomComputed']);
const DEPS_HOOKS = new Set(['useEffect', 'useLayoutEffect', 'useInsertionEffect', 'useCallback', 'useMemo', 'useImperativeHandle']);
const FREE_CALLBACK_HOOKS = new Set(['useEffect', 'useLayoutEffect', 'useInsertionEffect', 'useCallback', 'useImperativeHandle', 'useLoomEffect', 'useLoomLayoutEffect', 'useLoomMount']);
const STRING_METHODS = new Set([
  'charAt', 'slice', 'substring', 'toUpperCase', 'toLowerCase', 'trim', 'trimStart', 'trimEnd', 'startsWith', 'endsWith',
  'includes', 'indexOf', 'padStart', 'padEnd', 'repeat', 'toString', 'toFixed',
]);
const REACTIVE_SOURCES = new Set(['react-native-loom', 'react-native/Libraries/Loom']);
const BINARY = new Set(['===', '!==', '==', '!=', '<', '>', '<=', '>=', '+', '-', '*', '/', '%']);
const nodePath = require('path');
const {isWidgetFunction, isJestMockFactory} = require('react-native-loom/babel/flow');

class Unbindable extends Error {}

module.exports = function listBindFeature(api) {
  const t = api.types;

  function importedFrom(path, name, source) {
    const binding = path.scope.getBinding(name);
    if (binding === undefined || binding.kind !== 'module' || !binding.path.isImportSpecifier() || binding.path.parent.source.value !== source) {
      return null;
    }
    return binding.path.node.imported.name || binding.path.node.imported.value;
  }

  function unwrap(path) {
    while (path.isTSAsExpression() || path.isTSNonNullExpression() || path.isTypeCastExpression() || path.isParenthesizedExpression() || path.isTSSatisfiesExpression()) {
      path = path.get('expression');
    }
    return path;
  }

  /** A JSX child that renders something: not whitespace between lines, not a container holding only a comment. */
  function rendersSomething(child) {
    if (child.isJSXText()) {
      return t.react.buildChildren({children: [child.node]}).length > 0;
    }
    return !(child.isJSXExpressionContainer() && child.get('expression').isJSXEmptyExpression());
  }

  function place(path, state) {
    const loc = path.node.loc;
    const file = (state.file.opts.filename || 'unknown').split('/').slice(-2).join('/');
    return file + ':' + (loc ? loc.start.line : 0);
  }

  // React Native's own View and Text modules, as files inside the package import them (`import View from
  // '../View/View'`, Pressable and the other built-in components) or as a library may (`react-native/Libraries/...`).
  const HOST_MODULES = [
    ['View', /(^|\/)Libraries\/Components\/View\/View(\.js)?$/],
    ['Text', /(^|\/)Libraries\/Text\/Text(\.js)?$/],
  ];

  /** `View` or `Text` of React Native: a host element whose props the compiler binds itself. */
  function hostKind(element) {
    const name = element.node.openingElement.name;
    if (!t.isJSXIdentifier(name)) {
      return null;
    }
    const imported = importedFrom(element, name.name, 'react-native');
    if (imported === 'View' || imported === 'Text') {
      return imported;
    }
    const binding = element.scope.getBinding(name.name);
    if (binding === undefined || binding.kind !== 'module' || !binding.path.isImportDefaultSpecifier()) {
      return null;
    }
    let source = binding.path.parent.source.value;
    if (source.startsWith('.')) {
      const filename = element.hub && element.hub.file && element.hub.file.opts.filename;
      if (!filename) {
        return null;
      }
      source = nodePath.join(nodePath.dirname(filename), source);
    }
    for (const [kind, pattern] of HOST_MODULES) {
      if (pattern.test(source)) {
        return kind;
      }
    }
    return null;
  }

  /** `<Fragment>` or `<React.Fragment>` from react: an element that may carry no props but `key` and `children`. */
  function isFragment(element) {
    const name = element.node.openingElement.name;
    if (t.isJSXIdentifier(name)) {
      return importedFrom(element, name.name, 'react') === 'Fragment';
    }
    if (t.isJSXMemberExpression(name) && t.isJSXIdentifier(name.object) && name.property.name === 'Fragment') {
      const binding = element.scope.getBinding(name.object.name);
      if (binding === undefined) {
        return name.object.name === 'React';
      }
      return (
        binding.kind === 'module' &&
        (binding.path.isImportDefaultSpecifier() || binding.path.isImportNamespaceSpecifier()) &&
        binding.path.parent.source.value === 'react'
      );
    }
    return false;
  }

  /**
   * Gives `element` its `loomBind` / `loomProps`. A Fragment takes no props (React warns about any other than `key` and
   * `children`), so for one the value is evaluated next to the element instead: what the runtime decides from it (a
   * Fragment given item data puts the row type in values mode) is the same, and the element is untouched.
   */
  function attachLoom(element, name, value) {
    if (!isFragment(element)) {
      element.node.openingElement.attributes.push(t.jsxAttribute(t.jsxIdentifier(name), t.jsxExpressionContainer(value)));
      return;
    }
    const sequence = t.sequenceExpression([value, element.node]);
    if (element.parentPath.isJSXElement() || element.parentPath.isJSXFragment()) {
      element.replaceWith(t.jsxExpressionContainer(sequence));
    } else {
      element.replaceWith(sequence);
    }
  }

  function elementTypeExpression(name) {
    if (t.isJSXIdentifier(name)) {
      return /^[a-z]/.test(name.name) ? t.stringLiteral(name.name) : t.identifier(name.name);
    }
    if (t.isJSXMemberExpression(name)) {
      return t.memberExpression(elementTypeExpression(name.object), t.identifier(name.property.name));
    }
    return null;
  }

  function hookName(call) {
    const callee = call.node.callee;
    if (t.isIdentifier(callee)) {
      return callee.name;
    }
    if (t.isMemberExpression(callee) && t.isIdentifier(callee.property)) {
      return callee.property.name;
    }
    return null;
  }

  function loomHook(call) {
    const callee = call.node.callee;
    if (!t.isIdentifier(callee)) {
      return null;
    }
    const imported = importedFrom(call, callee.name, 'react-native-loom') ?? importedFrom(call, callee.name, 'react-native/Libraries/Loom');
    return SIGNAL_HOOKS.has(imported) ? imported : null;
  }

  /** Whether the function returns JSX (directly, or as a branch of a conditional or a logical expression). */
  function returnsJsx(fn) {
    const isJsx = node => {
      if (node == null) {
        return false;
      }
      if (t.isJSXElement(node) || t.isJSXFragment(node)) {
        return true;
      }
      if (t.isConditionalExpression(node)) {
        return isJsx(node.consequent) || isJsx(node.alternate);
      }
      if (t.isLogicalExpression(node)) {
        return isJsx(node.right);
      }
      if (t.isParenthesizedExpression(node)) {
        return isJsx(node.expression);
      }
      return false;
    };
    if (!t.isBlockStatement(fn.node.body)) {
      return isJsx(fn.node.body);
    }
    let found = false;
    fn.traverse({
      Function(inner) {
        inner.skip();
      },
      ReturnStatement(ret) {
        if (isJsx(ret.node.argument)) {
          found = true;
        }
      },
    });
    return found;
  }

  function functionName(fn) {
    if (fn.isFunctionDeclaration() && fn.node.id != null) {
      return fn.node.id.name;
    }
    let outer = fn;
    while (outer.parentPath.isCallExpression()) {
      outer = outer.parentPath;
    }
    if (outer.parentPath.isVariableDeclarator() && t.isIdentifier(outer.parent.id)) {
      return outer.parent.id.name;
    }
    if (fn.parentPath.isJSXExpressionContainer() && fn.parentPath.parentPath.isJSXAttribute()) {
      return fn.parentPath.parent.name.name;
    }
    return null;
  }

  /**
   * A function compiled on its own: a declaration, a const, a `memo` / `forwardRef` argument, or a render prop of an
   * element (`renderItem={...}`). Any other function is part of the one around it (a handler, a render function given
   * as children, a `.map` callback): its JSX is that function's.
   */
  function isSeparate(fn) {
    if (fn.isFunctionDeclaration() || fn.parentPath.isVariableDeclarator() || fn.parentPath.isExportDefaultDeclaration()) {
      return true;
    }
    const parent = fn.parentPath;
    if (parent.isCallExpression() && parent.node.arguments[0] === fn.node) {
      const callee = parent.node.callee;
      const name = t.isIdentifier(callee) ? callee.name : t.isMemberExpression(callee) && t.isIdentifier(callee.property) ? callee.property.name : null;
      if (name === 'memo' || name === 'forwardRef') {
        return true;
      }
    }
    if (parent.isJSXExpressionContainer() && parent.parentPath.isJSXAttribute()) {
      return /^render/.test(parent.parent.name.name);
    }
    return takesRowProps(fn) && isStoredRender(fn);
  }

  const hookCallee = call => {
    const callee = call.node.callee;
    return t.isIdentifier(callee) ? callee.name : t.isMemberExpression(callee) && t.isIdentifier(callee.property) ? callee.property.name : null;
  };

  /** A render function kept as a class member, an object property, or the callback of `useCallback` / `useMemo`. */
  function isStoredRender(fn) {
    if (fn.isClassMethod() || fn.isObjectMethod()) {
      return true;
    }
    const parent = fn.parentPath;
    if (parent.isClassProperty() || parent.isObjectProperty()) {
      return parent.node.value === fn.node;
    }
    if (parent.isCallExpression() && parent.node.arguments[0] === fn.node) {
      return hookCallee(parent) === 'useCallback';
    }
    // `useMemo(() => ({item}) => <Row />, [])`: the function a memo callback returns.
    if (fn.isArrowFunctionExpression() && parent.isArrowFunctionExpression() && parent.node.body === fn.node) {
      const call = parent.parentPath;
      return call.isCallExpression() && call.node.arguments[0] === parent.node && hookCallee(call) === 'useMemo';
    }
    return false;
  }

  function takesRowProps(fn) {
    const param = fn.node.params[0];
    return param !== undefined && t.isObjectPattern(param);
  }

  /**
   * The props of a function: `{props: Map(local -> prop), object: binding of a `props` identifier, rest}`, or null when
   * it does not take props the compiler can follow.
   */
  function propsOf(fn) {
    const param = fn.get('params')[0];
    const out = {locals: new Map(), object: null, rest: null, defaults: new Set(), param};
    if (param === undefined) {
      return out;
    }
    if (param.isObjectPattern()) {
      for (const property of param.get('properties')) {
        if (property.isRestElement()) {
          if (t.isIdentifier(property.node.argument)) {
            out.rest = property.node.argument.name;
          }
          continue;
        }
        const key = property.node.key;
        if (property.node.computed || !(t.isIdentifier(key) || t.isStringLiteral(key))) {
          return null;
        }
        const prop = t.isIdentifier(key) ? key.name : key.value;
        let value = property.get('value');
        if (value.isAssignmentPattern()) {
          out.defaults.add(prop);
          value = value.get('left');
        }
        if (!value.isIdentifier()) {
          return null; // a nested pattern: not followed
        }
        out.locals.set(value.node.name, prop);
      }
      return out;
    }
    if (param.isIdentifier()) {
      const name = functionName(fn);
      const component = name !== null && /^[A-Z]/.test(name);
      if (component || param.node.name === 'props' || param.node.name === 'info') {
        out.object = param.node.name;
        return out;
      }
    }
    return null;
  }

  // ---------------------------------------------------------------------------------------------------------------
  // One function

  function compileFunction(fn, ctx) {
    if (fn.node.loomListBound === true || !isSeparate(fn) || !returnsJsx(fn)) {
      return;
    }
    const props = propsOf(fn);
    if (props === null) {
      return;
    }
    fn.node.loomListBound = true;
    const hoistedBefore = ctx.hoisted.length;
    const scope = fn.scope;
    const name = functionName(fn);
    const rootChoiceFree = name === null || !/^[A-Z]/.test(name); // a row function chooses its root by item type
    const verdicts = new Map(); // prop -> true | reason
    const hookProps = new Set(); // props passed to a hook with a spread argument: a verdict, never a reason for a getter
    const lpId = scope.generateUidIdentifier('lp');
    // Helpers inlined at compile time (`avatarUri(item.id)`): their parameters stand for the call's argument programs.
    const inlineEnvs = [];
    const inlineStack = [];
    const state = ctx.state;
    const where = path => place(path, state);

    // The bindings that carry props: the destructured locals, or `props` itself.
    const carriers = new Map(); // Binding -> {prop} | {object: true}
    for (const [local, prop] of props.locals) {
      const binding = scope.getBinding(local);
      if (binding !== undefined) {
        carriers.set(binding, {prop});
      }
    }
    if (props.object !== null) {
      const binding = scope.getBinding(props.object);
      if (binding !== undefined) {
        carriers.set(binding, {object: true});
      }
    }
    // Aliases: `const x = <expression of props>` and `const {a, b} = item` in the function's own body.
    const aliases = new Map(); // Binding -> {init: path, key?: string}
    fn.traverse({
      Function(inner) {
        inner.skip();
      },
      VariableDeclarator(declarator) {
        if (declarator.parentPath.node.kind !== 'const' || declarator.scope !== scope) {
          return;
        }
        const id = declarator.get('id');
        const init = declarator.get('init');
        if (!init.node) {
          return;
        }
        if (id.isIdentifier()) {
          const binding = scope.getBinding(id.node.name);
          if (binding !== undefined && binding.constant && !isHookCall(init)) {
            aliases.set(binding, {init});
          }
        } else if (id.isObjectPattern()) {
          for (const property of id.get('properties')) {
            if (property.isObjectProperty() && !property.node.computed && t.isIdentifier(property.node.key) && property.get('value').isIdentifier()) {
              const binding = scope.getBinding(property.node.value.name);
              if (binding !== undefined && binding.constant) {
                aliases.set(binding, {init, key: property.node.key.name});
              }
            }
          }
        }
      },
    });

    // An alias is one only when its value reads a prop, another alias or a signal (to a fixpoint).
    const candidates = new Map(aliases);
    aliases.clear();
    for (let changed = true; changed; ) {
      changed = false;
      for (const [binding, alias] of candidates) {
        if (!aliases.has(binding) && touches(alias.init)) {
          aliases.set(binding, alias);
          changed = true;
        }
      }
    }
    if (carriers.size === 0 && aliases.size === 0 && !usesSignals(fn)) {
      fn.node.loomListBound = false;
      return; // nothing in it can follow an item
    }

    function usesSignals(target) {
      let found = false;
      target.traverse({
        CallExpression(call) {
          if (loomHook(call) !== null) {
            found = true;
            call.stop();
          }
        },
      });
      return found;
    }

    function isHookCall(path) {
      return path.isCallExpression() && /^use[A-Z0-9]/.test(hookName(path) || '');
    }

    /** The prop a carrier reference stands for (or null for the `props` object itself). */
    function carrierOf(path) {
      if (!path.isIdentifier()) {
        return undefined;
      }
      const binding = path.scope.getBinding(path.node.name);
      return binding === undefined ? undefined : carriers.get(binding);
    }

    function aliasOf(path) {
      if (!path.isIdentifier()) {
        return undefined;
      }
      const binding = path.scope.getBinding(path.node.name);
      return binding === undefined ? undefined : aliases.get(binding);
    }

    function signalOf(path) {
      if (!path.isIdentifier()) {
        return false;
      }
      const binding = path.scope.getBinding(path.node.name);
      if (binding === undefined || binding.kind !== 'const' || !binding.path.isVariableDeclarator()) {
        return false;
      }
      const init = binding.path.get('init');
      return init.isCallExpression() && loomHook(init) !== null;
    }

    /** Whether the expression reads a prop, an alias of one, or a signal. */
    function touches(path) {
      let found = false;
      const check = inner => {
        if (carrierOf(inner) !== undefined || aliasOf(inner) !== undefined || signalOf(inner) || inlinedParam(inner) !== undefined) {
          found = true;
        }
      };
      check(path);
      if (!found) {
        path.traverse({
          Identifier(inner) {
            if (inner.isReferencedIdentifier()) {
              check(inner);
              if (found) {
                inner.stop();
              }
            }
          },
        });
      }
      return found;
    }

    // ---- Programs

    /** A site: one element's bindings or provenance. `vals` are runtime values, `sigs` the signals read. */
    function newSite() {
      return {vals: [], sigs: [], props: new Set(), signals: []};
    }

    function addVal(site, node) {
      site.vals.push(node);
      return site.vals.length - 1;
    }


    function inlinedParam(path) {
      if (inlineEnvs.length === 0 || !path.isIdentifier()) {
        return undefined;
      }
      const binding = path.scope.getBinding(path.node.name);
      for (let i = inlineEnvs.length - 1; i >= 0; i--) {
        const found = inlineEnvs[i].get(binding);
        if (found !== undefined) {
          return found;
        }
      }
      return undefined;
    }

    /**
     * A call to a module-level function whose body is one expression, compiled as that expression over the call's
     * arguments: a URL or label helper binds natively instead of needing a props getter. Only when every module name
     * the body reads is the same binding at the call site.
     */
    function inlineCall(path, site) {
      const callee = path.get('callee');
      if (!callee.isIdentifier() || inlineStack.length >= 4) {
        return null;
      }
      const binding = path.scope.getBinding(callee.node.name);
      if (binding === undefined || !binding.constant || binding.scope !== ctx.program.scope) {
        return null;
      }
      let target = binding.path;
      if (target.isVariableDeclarator()) {
        target = target.get('init');
      }
      if (!target || !target.node || !(target.isFunctionDeclaration() || target.isArrowFunctionExpression() || target.isFunctionExpression())) {
        return null;
      }
      if (inlineStack.includes(target.node) || target.node.async || target.node.generator) {
        return null;
      }
      let body = target.get('body');
      if (body.isBlockStatement()) {
        const statements = body.get('body');
        if (statements.length !== 1 || !statements[0].isReturnStatement() || statements[0].node.argument == null) {
          return null;
        }
        body = statements[0].get('argument');
      }
      const params = target.get('params');
      const args = path.get('arguments');
      if (!params.every(param => param.isIdentifier()) || args.some(arg => arg.isSpreadElement())) {
        return null;
      }
      const paramBindings = params.map(param => target.scope.getBinding(param.node.name));
      let sameNames = true;
      const checkName = inner => {
        const own = inner.scope.getBinding(inner.node.name);
        if (own === undefined || paramBindings.includes(own)) {
          return;
        }
        if (path.scope.getBinding(inner.node.name) !== own) {
          sameNames = false;
        }
      };
      if (body.isIdentifier()) {
        checkName(body);
      }
      body.traverse({
        Function(inner) {
          sameNames = false;
          inner.stop();
        },
        Identifier(inner) {
          if (inner.isReferencedIdentifier()) {
            checkName(inner);
          }
        },
      });
      if (!sameNames) {
        return null;
      }
      const env = new Map();
      paramBindings.forEach((paramBinding, i) => env.set(paramBinding, i < args.length ? program(args[i], site) : ['l', null]));
      inlineEnvs.push(env);
      inlineStack.push(target.node);
      try {
        return program(body, site);
      } finally {
        inlineEnvs.pop();
        inlineStack.pop();
      }
    }

    /**
     * What the `reactive` feature made of a JSX read: `_loomR.derive(() => expr)` is `expr`, `_loomR.read(x)` is
     * `x.value` (the signal itself when `x` is one). Null for anything else.
     */
    function reactiveRead(path) {
      if (!path.isCallExpression()) {
        return null;
      }
      const callee = path.get('callee');
      if (!callee.isMemberExpression() || callee.node.computed || !callee.get('object').isIdentifier()) {
        return null;
      }
      const binding = path.scope.getBinding(callee.node.object.name);
      if (
        binding === undefined ||
        !binding.path.isImportSpecifier() ||
        (binding.path.node.imported.name || binding.path.node.imported.value) !== '__loom' ||
        !REACTIVE_SOURCES.has(binding.path.parent.source.value)
      ) {
        return null;
      }
      const name = callee.node.property.name;
      const first = path.get('arguments.0');
      if (name === 'derive' && first.isArrowFunctionExpression() && !first.get('body').isBlockStatement()) {
        return {kind: 'expression', path: first.get('body')};
      }
      if (name === 'read' && first.node != null) {
        return {kind: 'value', path: first};
      }
      return null;
    }

    function program(path, site) {
      path = unwrap(path);
      const reactive = reactiveRead(path);
      if (reactive !== null) {
        if (reactive.kind === 'expression') {
          return program(reactive.path, site);
        }
        return signalOf(reactive.path) ? program(reactive.path, site) : ['get', program(reactive.path, site), 'value'];
      }
      const node = path.node;
      const param = inlinedParam(path);
      if (param !== undefined) {
        return param;
      }
      if (!touches(path)) {
        if (t.isStringLiteral(node) || t.isNumericLiteral(node) || t.isBooleanLiteral(node)) {
          return ['l', node.value];
        }
        if (t.isNullLiteral(node) || (t.isIdentifier(node) && node.name === 'undefined')) {
          return ['l', null];
        }
        if (t.isTemplateLiteral(node) && node.expressions.length === 0) {
          return ['l', node.quasis[0].value.cooked];
        }
        return ['v', addVal(site, t.cloneNode(node, true))];
      }
      const carrier = carrierOf(path);
      if (carrier !== undefined) {
        if (carrier.object === true) {
          throw new Unbindable('the props object is used as a value');
        }
        site.props.add(carrier.prop);
        return ['a', carrier.prop, addVal(site, t.identifier(node.name))];
      }
      const alias = aliasOf(path);
      if (alias !== undefined) {
        const base = program(alias.init, site);
        return alias.key !== undefined ? ['get', base, alias.key] : base;
      }
      if (signalOf(path)) {
        site.signals.push(node.name);
        site.sigs.push(t.identifier(node.name));
        return ['g', site.sigs.length - 1];
      }
      if ((path.isMemberExpression() || path.isOptionalMemberExpression()) && !node.computed && node.property.name === 'value' && signalOf(path.get('object'))) {
        return program(path.get('object'), site); // `sig.value`: the signal (in a computed's body)
      }
      if (path.isMemberExpression() || path.isOptionalMemberExpression()) {
        const object = path.get('object');
        let key;
        if (!node.computed) {
          key = node.property.name;
        } else if (t.isStringLiteral(node.property) || t.isNumericLiteral(node.property)) {
          key = String(node.property.value);
        } else {
          throw new Unbindable('a computed property `' + code(path) + '`');
        }
        const objectCarrier = carrierOf(object);
        if (objectCarrier !== undefined && objectCarrier.object === true) {
          site.props.add(key);
          return ['a', key, addVal(site, t.memberExpression(t.identifier(object.node.name), t.identifier(key)))];
        }
        return ['get', program(object, site), key];
      }
      if (path.isConditionalExpression()) {
        return ['?', program(path.get('test'), site), program(path.get('consequent'), site), program(path.get('alternate'), site)];
      }
      if (path.isLogicalExpression()) {
        return [node.operator, program(path.get('left'), site), program(path.get('right'), site)];
      }
      if (path.isBinaryExpression() && BINARY.has(node.operator)) {
        return [node.operator, program(path.get('left'), site), program(path.get('right'), site)];
      }
      if (path.isUnaryExpression()) {
        if (node.operator === '!') {
          return ['!', program(path.get('argument'), site)];
        }
        if (node.operator === '-') {
          return ['neg', program(path.get('argument'), site)];
        }
        if (node.operator === '+') {
          return ['num', program(path.get('argument'), site)];
        }
      }
      if (path.isTemplateLiteral()) {
        const parts = ['tpl'];
        const quasis = node.quasis;
        const expressions = path.get('expressions');
        for (let i = 0; i < quasis.length; i++) {
          if (quasis[i].value.cooked !== '') {
            parts.push(['l', quasis[i].value.cooked]);
          }
          if (i < expressions.length) {
            parts.push(program(expressions[i], site));
          }
        }
        return parts;
      }
      if (path.isCallExpression() || path.isOptionalCallExpression()) {
        const callee = path.get('callee');
        if (callee.isIdentifier() && (node.callee.name === 'String' || node.callee.name === 'Number') && node.arguments.length === 1) {
          return [node.callee.name === 'String' ? 'str' : 'num', program(path.get('arguments')[0], site)];
        }
        if ((callee.isMemberExpression() || callee.isOptionalMemberExpression()) && !callee.node.computed && STRING_METHODS.has(callee.node.property.name)) {
          const out = ['call', callee.node.property.name, program(callee.get('object'), site)];
          for (const argument of path.get('arguments')) {
            out.push(program(argument, site));
          }
          return out;
        }
        const inlined = inlineCall(path, site);
        if (inlined !== null) {
          return inlined;
        }
        // Any other function the item does not choose (a helper, an import): JS calls just it per item while fields
        // are sent (`['fn', k, args...]`); the rest of the binding stays native.
        if (!touches(callee) && !isHookName(hookName(path)) && !path.isOptionalCallExpression() && path.get('arguments').every(arg => !arg.isSpreadElement())) {
          // `['fn', k, site, args...]` (vals[k] is the function) or `['fnm', k, method, site, args...]` (vals[k] the
          // object, so the method keeps its `this`). `site` names the call: one field per call site and arguments.
          const loc = node.loc;
          const callSite = nodePath.basename(state.file.opts.filename || 'unknown') + ':' + (loc ? loc.start.line + ':' + loc.start.column : String(ctx.sites++));
          let out;
          if ((callee.isMemberExpression() || callee.isOptionalMemberExpression()) && !callee.node.computed) {
            out = ['fnm', addVal(site, t.cloneNode(callee.node.object, true)), callee.node.property.name, callSite];
          } else {
            out = ['fn', addVal(site, t.cloneNode(node.callee, true)), callSite];
          }
          for (const argument of path.get('arguments')) {
            out.push(program(argument, site));
          }
          return out;
        }
        throw new Unbindable('a call `' + code(path) + '`');
      }
      if (path.isObjectExpression()) {
        const out = ['obj'];
        for (const property of path.get('properties')) {
          if (!property.isObjectProperty() || property.node.computed || !(t.isIdentifier(property.node.key) || t.isStringLiteral(property.node.key))) {
            throw new Unbindable('an object with computed or spread keys');
          }
          out.push(t.isIdentifier(property.node.key) ? property.node.key.name : property.node.key.value, program(property.get('value'), site));
        }
        return out;
      }
      if (path.isArrayExpression()) {
        const out = ['arr'];
        for (const element of path.get('elements')) {
          if (!element.node || element.isSpreadElement()) {
            throw new Unbindable('an array with holes or spreads');
          }
          out.push(program(element, site));
        }
        return out;
      }
      throw new Unbindable('`' + code(path) + '`');
    }

    function code(path) {
      const text = path.getSource ? path.getSource() : '';
      return (text || path.node.type).replace(/\s+/g, ' ').slice(0, 60);
    }

    /** Member chains on item data become null-safe, for a branch that renders although its condition is false. */
    function nullSafe(path) {
      const visit = inner => {
        if ((inner.isMemberExpression() || inner.isCallExpression()) && touches(inner)) {
          if (inner.isMemberExpression()) {
            inner.replaceWith(t.optionalMemberExpression(inner.node.object, inner.node.property, inner.node.computed, true));
          } else if (t.isMemberExpression(inner.node.callee) || t.isOptionalMemberExpression(inner.node.callee)) {
            inner.replaceWith(t.optionalCallExpression(inner.node.callee, inner.node.arguments, true));
          }
        }
      };
      path.traverse({
        Function(inner) {
          inner.skip();
        },
        exit(inner) {
          visit(inner);
        },
      });
      visit(path);
    }

    function hoist(value) {
      const id = ctx.program.scope.generateUidIdentifier('loomP');
      ctx.hoisted.push(t.variableDeclaration('const', [t.variableDeclarator(id, t.valueToNode(value))]));
      return id;
    }

    function guard(site) {
      let test = t.binaryExpression('!==', t.cloneNode(lpId), t.identifier('undefined'));
      for (const signal of site.signals) {
        test = t.logicalExpression('||', test, t.binaryExpression('!==', t.memberExpression(t.identifier(signal), t.identifier('loomItem')), t.identifier('undefined')));
      }
      return test;
    }

    /** In a cell, and the condition follows the item there (it is not a constant of this cell). */
    function dynamicTest(cond, site) {
      const resolved = t.callExpression(runtime('dyn'), [t.cloneNode(lpId), hoist(cond), t.arrayExpression(site.vals.map(v => t.cloneNode(v, true))), t.arrayExpression(site.sigs.map(v => t.cloneNode(v, true)))]);
      return t.logicalExpression('&&', guard(site), resolved);
    }

    /**
     * The reads of item data in a branch a cell renders although its condition is false are null-safe there. Outside a
     * cell (`guard`) the source expression runs unchanged; with no `site` the whole subtree is a cell-only copy.
     */
    function safeBranch(branch, site) {
      const hasJsx = expression => {
        let found = expression.isJSXElement() || expression.isJSXFragment();
        if (!found) {
          expression.traverse({
            'JSXElement|JSXFragment'(inner) {
              found = true;
              inner.stop();
            },
          });
        }
        return found;
      };
      branch.traverse({
        JSXExpressionContainer(container) {
          const expression = container.get('expression');
          if (container.parentPath.isJSXAttribute() && /^loom/.test(container.parent.name.name)) {
            return; // the bindings this plugin emitted
          }
          if (expression.isJSXEmptyExpression() || expression.node.loomSafe === true || expression.isFunction() || hasJsx(expression) || !touches(expression)) {
            return;
          }
          const original = site === null ? null : t.cloneNode(expression.node, true);
          nullSafe(expression);
          if (site !== null) {
            expression.replaceWith(t.conditionalExpression(guard(site), expression.node, original));
          }
          expression.node.loomSafe = true;
        },
      });
    }

    function runtime(name) {
      return t.memberExpression(t.cloneNode(ctx.rt), t.identifier(name));
    }

    function fail(props, reason) {
      for (const prop of props) {
        if (verdicts.get(prop) === true || !verdicts.has(prop)) {
          verdicts.set(prop, reason);
        }
      }
    }

    function succeed(props) {
      for (const prop of props) {
        if (!verdicts.has(prop)) {
          verdicts.set(prop, true);
        }
      }
    }

    // ---- Elements

    const elementSites = new Map(); // JSXElement node -> {entries, site, show}
    /** AST rewrites that move elements (visibility): applied once every read was judged against the original tree. */
    const rewrites = [];
    /** Rewrites that wrap a row function's return value: after every other rewrite of it. */
    const lateRewrites = [];

    function siteOf(element) {
      let entry = elementSites.get(element.node);
      if (entry === undefined) {
        entry = {element, entries: [], site: newSite(), show: null, root: false, done: new Set()};
        elementSites.set(element.node, entry);
      }
      return entry;
    }

    /** One attribute of an element: compiled once, whatever the number of prop reads in it. */
    function compileAttribute(element, attribute) {
      const entry = siteOf(element);
      const name = attribute.node.name.name;
      if (entry.done.has(name)) {
        return;
      }
      entry.done.add(name);
      const value = attribute.get('value');
      const host = hostKind(element);
      const expression = value.isJSXExpressionContainer() ? value.get('expression') : value;
      const before = new Set(entry.site.props);
      try {
        if (host !== null && name === 'style') {
          compileStyle(entry, expression);
        } else {
          const prog = program(expression, entry.site);
          entry.entries.push([name, prog]);
        }
        succeed(newProps(entry.site, before));
      } catch (error) {
        if (!(error instanceof Unbindable)) {
          throw error;
        }
        fail(newProps(entry.site, before), 'the prop `' + name + '` of <' + elementName(element) + '> is ' + error.message + ' at ' + where(attribute));
        allPropsIn(expression).forEach(prop => fail([prop], 'the prop `' + name + '` of <' + elementName(element) + '> is ' + error.message + ' at ' + where(attribute)));
      }
    }

    function newProps(site, before) {
      return [...site.props].filter(prop => !before.has(prop));
    }

    function allPropsIn(path, seen = new Set()) {
      const found = new Set();
      if (seen.has(path.node)) {
        return found; // an alias that reads itself, directly or through other aliases
      }
      seen.add(path.node);
      const check = inner => {
        const carrier = carrierOf(inner);
        if (carrier !== undefined && carrier.prop !== undefined) {
          found.add(carrier.prop);
        }
        const alias = aliasOf(inner);
        if (alias !== undefined) {
          allPropsIn(alias.init, seen).forEach(prop => found.add(prop));
        }
        if (inner.isMemberExpression() && carrierOf(inner.get('object')) !== undefined && carrierOf(inner.get('object')).object === true && !inner.node.computed) {
          found.add(inner.node.property.name);
        }
      };
      check(path);
      path.traverse({
        Identifier(inner) {
          if (inner.isReferencedIdentifier()) {
            check(inner);
          }
        },
        MemberExpression(inner) {
          check(inner);
        },
      });
      return found;
    }

    function elementName(element) {
      const name = element.node.openingElement.name;
      return t.isJSXIdentifier(name) ? name.name : t.isJSXMemberExpression(name) ? name.object.name + '.' + name.property.name : 'element';
    }

    /** A host style: each key of an object layer that reads props is a binding of that key. */
    function compileStyle(entry, expression) {
      expression = unwrap(expression);
      const layers = expression.isArrayExpression() ? expression.get('elements') : [expression];
      for (const layer of layers) {
        if (!layer.node || !touches(layer)) {
          continue;
        }
        const inner = unwrap(layer);
        if (!inner.isObjectExpression()) {
          throw new Unbindable('a style chosen by the item (`' + code(inner) + '`); bind the keys instead');
        }
        for (const property of inner.get('properties')) {
          if (!property.isObjectProperty() || property.node.computed || !(t.isIdentifier(property.node.key) || t.isStringLiteral(property.node.key))) {
            throw new Unbindable('a style with a computed or spread key');
          }
          if (!touches(property.get('value'))) {
            continue;
          }
          const key = t.isIdentifier(property.node.key) ? property.node.key.name : property.node.key.value;
          entry.entries.push(['style.' + key, program(property.get('value'), entry.site)]);
        }
      }
    }

    /** The children of a Text that read props: one text binding, the children merged into one string child. */
    function compileText(element) {
      const entry = siteOf(element);
      if (entry.done.has('#text')) {
        return;
      }
      entry.done.add('#text');
      const before = new Set(entry.site.props);
      const children = element.get('children').filter(rendersSomething);
      try {
        const parts = [];
        const values = [];
        for (const child of children) {
          if (child.isJSXText()) {
            const text = t.react.buildChildren({children: [child.node]})[0].value;
            parts.push(['l', text]);
            values.push(t.stringLiteral(text));
          } else if (child.isJSXExpressionContainer() && !child.get('expression').isJSXEmptyExpression()) {
            const expression = child.get('expression');
            if (expression.isJSXElement() || expression.isJSXFragment()) {
              throw new Unbindable('mixed with elements (a Text whose children read item data holds only text)');
            }
            parts.push(program(expression, entry.site));
            values.push(expression.node);
          } else {
            throw new Unbindable('mixed with elements (a Text whose children read item data holds only text)');
          }
        }
        entry.entries.push(['text', parts.length === 1 ? parts[0] : ['cat', ...parts]]);
        if (children.length > 1) {
          // One raw text child: native writes one text node. React shows the same string.
          const merged = t.callExpression(runtime('text'), [t.arrayExpression(values.map(value => t.cloneNode(value, true)))]);
          for (const child of children) {
            child.remove();
          }
          element.node.children = [t.jsxExpressionContainer(merged)];
        }
        succeed(newProps(entry.site, before));
      } catch (error) {
        if (!(error instanceof Unbindable)) {
          throw error;
        }
        const reason = 'the text of <' + elementName(element) + '> is ' + error.message + ' at ' + where(element);
        fail(newProps(entry.site, before), reason);
        for (const child of children) {
          allPropsIn(child).forEach(prop => fail([prop], reason));
        }
      }
    }

    /**
     * Outside a cell React keeps a component that both branches have at the same position (`extra.loomUnfolded`, set by
     * the core's babel/switches.js), so such a conditional stays one child there: the first container holds the source's
     * conditional, the others nothing.
     */
    function keepOutsideCell(containers, consequent, alternate, original, inCell) {
      if (!switches(consequent) || !switches(alternate)) {
        return;
      }
      containers.forEach((container, i) => {
        foldInCell(container.expression);
        container.expression = t.conditionalExpression(inCell(), container.expression, i === 0 ? original : t.nullLiteral());
      });
    }

    function switches(node) {
      return (
        node.extra?.loomUnfolded === true ||
        (t.isConditionalExpression(node) && (switches(node.consequent) || switches(node.alternate))) ||
        (t.isLogicalExpression(node) && switches(node.right))
      );
    }

    /** A cell renders every branch, so none replaces another. */
    function foldInCell(node) {
      t.traverseFast(node, inner => {
        if (inner.extra?.loomUnfolded === true) {
          inner.extra = {...inner.extra, loomUnfolded: false};
        }
      });
    }

    /** `{cond && <El/>}`, `{cond ? <A/> : <B/>}`: every branch renders in a cell, each with its visibility. */
    function compileShow(container) {
      if (container.node.loomShow === true) {
        return;
      }
      container.node.loomShow = true;
      const expression = unwrap(container.get('expression'));
      const site = newSite();
      try {
        let branches;
        if (expression.isLogicalExpression() && expression.node.operator === '&&') {
          branches = [[expression.get('left'), false, expression.get('right')]];
        } else if (expression.isConditionalExpression()) {
          branches = [
            [expression.get('test'), false, expression.get('consequent')],
            [expression.get('test'), true, expression.get('alternate')],
          ];
        } else {
          throw new Unbindable('a child chosen by the item (`' + code(expression) + '`)');
        }
        const replacements = [];
        for (const [test, negate, branch] of branches) {
          const inner = unwrap(branch);
          if (inner.isNullLiteral() || (inner.isIdentifier() && inner.node.name === 'undefined') || inner.isBooleanLiteral()) {
            continue;
          }
          if (!inner.isJSXElement()) {
            throw new Unbindable('a conditional branch that is not one element (`' + code(inner) + '`)');
          }
          const cond = program(test, site);
          replacements.push({test, negate, element: inner, cond: negate ? ['!', cond] : cond});
        }
        succeed(site.props);
        // Each branch: shown when its condition holds; in a cell where the condition follows the item, always rendered
        // (its visibility is bound).
        const out = [];
        const dynamic = dynamicTest(replacements.length > 0 ? replacements[0].cond : ['l', null], site);
        for (const replacement of replacements) {
          const entry = siteOf(replacement.element);
          entry.show = {cond: replacement.cond, site};
          const testNode = t.cloneNode(unwrap(replacement.test).node, true);
          const shown = t.logicalExpression('||', t.cloneNode(dynamic, true), replacement.negate ? t.unaryExpression('!', testNode) : testNode);
          out.push(t.jsxExpressionContainer(t.conditionalExpression(shown, replacement.element.node, t.nullLiteral())));
        }
        rewrites.push(() => {
          if (expression.isConditionalExpression()) {
            const {consequent, alternate} = expression.node;
            keepOutsideCell(out, consequent, alternate, t.cloneNode(expression.node, true), () => guard(site));
          }
          replacements.forEach(replacement => safeBranch(replacement.element, site));
          container.replaceWithMultiple(out.length === 0 ? [t.jsxExpressionContainer(t.nullLiteral())] : out);
        });
      } catch (error) {
        if (!(error instanceof Unbindable)) {
          throw error;
        }
        const reason = 'a child is ' + error.message + ' at ' + where(container);
        fail(site.props, reason);
        allPropsIn(expression).forEach(prop => fail([prop], reason));
      }
    }

    // ---- Classify every read of a prop

    const roots = [];
    fn.traverse({
      Function(inner) {
        inner.skip(); // a nested function's returns are not this function's roots
      },
      ReturnStatement(ret) {
        if (ret.getFunctionParent() === fn) {
          roots.push(ret.get('argument'));
        }
      },
    });
    if (!t.isBlockStatement(fn.node.body)) {
      roots.push(fn.get('body'));
    }

    const references = [];
    for (const [binding] of carriers) {
      references.push(...binding.referencePaths);
    }
    for (const [binding] of aliases) {
      references.push(...binding.referencePaths);
    }
    const signalRefs = [];
    scope.traverse(fn.node, {
      Identifier(inner) {
        if (inner.isReferencedIdentifier() && signalOf(inner)) {
          signalRefs.push(inner);
        }
      },
    });

    for (const ref of [...references, ...signalRefs]) {
      if (ref.removed || !ref.node) {
        continue;
      }
      const isSignalRef = signalOf(ref);
      classify(ref, isSignalRef);
    }

    function propsOfRef(ref) {
      const carrier = carrierOf(ref);
      if (carrier !== undefined) {
        if (carrier.object === true) {
          return ref.parentPath.isMemberExpression() && !ref.parent.computed ? [ref.parent.property.name] : ['*'];
        }
        return [carrier.prop];
      }
      const alias = aliasOf(ref);
      return alias !== undefined ? [...allPropsIn(alias.init)] : [];
    }

    function classify(ref, isSignalRef) {
      for (let up = ref; up !== fn; up = up.parentPath) {
        if (up == null || up.removed) {
          return; // inside a subtree a rewrite of this function replaced (its new copy is judged where it went)
        }
      }
      // A read inside a function compiled on its own (a nested row function): a closure value there, its business.
      for (let owner = ref.getFunctionParent(); owner != null && owner !== fn; owner = owner.getFunctionParent()) {
        if (owner.node.loomListBound === true || isSeparate(owner)) {
          return;
        }
      }
      let at = ref;
      while (at.parentPath != null && at !== fn) {
        const parent = at.parentPath;
        if (at.isFunction() && at !== fn && parent.isCallExpression() && reactiveRead(parent) !== null) {
          at = parent; // a JSX read the reactive feature wrapped: the expression is the attribute's own
          continue;
        }
        if (at.isFunction() && at !== fn) {
          const call = parent.isCallExpression() ? parent : null;
          if (call !== null && loomHook(call) === 'useLoomComputed') {
            compileComputed(call);
            return;
          }
          if (isSignalRef || isFreeFunction(at)) {
            return; // a handler, an effect: the render when the list rests puts its closure on the item on screen
          }
          if (call !== null && hookName(call) === 'useMemo') {
            fail(propsOfRef(ref), 'it is read in useMemo at ' + where(call));
            return;
          }
          fail(propsOfRef(ref), 'it is read in a function that runs while rendering (`' + code(at).slice(0, 40) + '`) at ' + where(at));
          return;
        }
        if (parent.isJSXAttribute()) {
          const attribute = parent;
          const element = attribute.parentPath.parentPath;
          const name = attribute.node.name.name;
          if (name === 'key' || name === 'ref' || /^on[A-Z]/.test(name) || name === 'loomBind' || name === 'loomProps') {
            return; // free: keys and handlers do not reach the views
          }
          compileAttribute(element, attribute);
          return;
        }
        if (parent.isJSXSpreadAttribute()) {
          const carrier = carrierOf(ref);
          if (at === ref && carrier !== undefined && carrier.object === true) {
            compileRestSpread(parent.parentPath.parentPath, []); // `{...props}`: every prop flows through
            return;
          }
          fail(propsOfRef(ref), 'it is spread into <' + elementName(parent.parentPath.parentPath) + '> at ' + where(parent));
          return;
        }
        if (parent.isJSXExpressionContainer() && parent.parentPath.isJSXElement()) {
          const element = parent.parentPath;
          const expression = unwrap(parent.get('expression'));
          const branchesAreElements =
            (expression.isLogicalExpression() && expression.node.operator === '&&' && t.isJSXElement(unwrap(expression.get('right')).node)) ||
            (expression.isConditionalExpression() && (t.isJSXElement(unwrap(expression.get('consequent')).node) || t.isJSXElement(unwrap(expression.get('alternate')).node)));
          if (branchesAreElements) {
            const test = expression.isConditionalExpression() ? expression.get('test') : expression.get('left');
            if (isInside(ref, test)) {
              compileShow(parent);
              return;
            }
          }
          if (hostKind(element) === 'Text') {
            compileText(element);
            return;
          }
          if (hostKind(element) === null) {
            // A child of a component: its `children` prop.
            compileChildren(element);
            return;
          }
          fail(propsOfRef(ref), 'it is a child of a View at ' + where(parent));
          return;
        }
        if (parent.isVariableDeclarator() && at.key === 'init') {
          const id = parent.get('id');
          const binding = id.isIdentifier() ? parent.scope.getBinding(id.node.name) : null;
          if ((binding != null && aliases.has(binding)) || (id.isObjectPattern() && parent.parentPath.node.kind === 'const' && parent.scope === scope)) {
            return; // an alias: judged where it is read
          }
          if (parent.get('init').isCallExpression() && loomHook(parent.get('init')) !== null) {
            return; // `const s = useLoomSignal(...)`: the hook call decides
          }
          fail(propsOfRef(ref), 'it is stored in `' + code(id) + '` at ' + where(parent));
          return;
        }
        if (parent.isCallExpression() && at.listKey === 'arguments') {
          const hook = hookName(parent);
          const args = parent.node.arguments;
          if (hook !== null && DEPS_HOOKS.has(hook) && at.node === args[args.length - 1] && t.isArrayExpression(at.node)) {
            return; // a dependency list
          }
          if (hook !== null && FREE_CALLBACK_HOOKS.has(hook)) {
            return;
          }
          const signalHook = loomHook(parent);
          if (signalHook === 'useLoomSignal' && at.node === args[0]) {
            compileSignalInit(parent);
            return;
          }
          if (hook !== null && /^use[A-Z0-9]/.test(hook)) {
            if (!isSignalRef && !resultOnlyInFunctions(parent)) {
              // The hook's value may be shown: a getter keeps the cell's value and checks per item that the hook is
              // given the same arguments (`hv`). A spread argument cannot be compared, so that stays a verdict (it
              // matters only when a parent gives this prop item data).
              if (parent.node.arguments.some(argument => t.isSpreadElement(argument))) {
                propsOfRef(ref).forEach(prop => hookProps.add(prop));
              }
              fail(propsOfRef(ref), 'it is passed to the hook `' + hook + '` at ' + where(parent));
            }
            return;
          }
          // Any other call: where its result goes decides (a binding checks the call itself).
        }
        if ((parent.isReturnStatement() && parent.getFunctionParent() === fn) || (parent === fn && at.key === 'body')) {
          if (isSignalRef) {
            return;
          }
          if (rootChoiceFree && at !== ref) {
            // A row function choosing its root element: the item type must decide it (as getItemType). The condition
            // is checked for every item of the type at runtime.
            compileRowChoice(at);
            return;
          }
          compileRootChoice(at);
          return;
        }
        const ownStatement = parent.isStatement() && parent.getFunctionParent() === fn;
        if (ownStatement && (parent.isIfStatement() || parent.isSwitchStatement() || parent.isForStatement() || parent.isWhileStatement() || parent.isForOfStatement() || parent.isForInStatement())) {
          if (isSignalRef) {
            fail([], '');
            return;
          }
          fail(propsOfRef(ref), 'it decides control flow at ' + where(parent));
          return;
        }
        if ((ownStatement && parent.isExpressionStatement()) || (parent.isAssignmentExpression() && parent.getFunctionParent() === fn)) {
          if (!isSignalRef) {
            fail(propsOfRef(ref), 'it is used in a statement at ' + where(parent));
          }
          return;
        }
        at = parent;
      }
      if (!isSignalRef) {
        fail(propsOfRef(ref), 'it is used at ' + where(ref));
      }
    }

    /**
     * A function that never runs while rendering: a handler (`on*`, `ref`), the callback of an effect or of
     * `useCallback`, or a const that only such places use. Anything else (a selector given to a store hook, a `.map`
     * callback, a render prop) runs during render, so its result would be stale for the next item.
     */
    function isFreeFunction(f, depth = 0) {
      const parent = f.parentPath;
      if (parent.isJSXExpressionContainer() && parent.parentPath.isJSXAttribute()) {
        const attribute = parent.parent.name.name;
        return /^on[A-Z]/.test(attribute) || attribute === 'ref';
      }
      if (parent.isCallExpression() && f.listKey === 'arguments') {
        const hook = hookName(parent);
        return hook !== null && FREE_CALLBACK_HOOKS.has(hook);
      }
      if (parent.isVariableDeclarator() && t.isIdentifier(parent.node.id) && depth < 3) {
        const binding = parent.scope.getBinding(parent.node.id.name);
        if (binding === undefined) {
          return false;
        }
        return binding.referencePaths.every(use => {
          const container = use.parentPath;
          if (container.isJSXExpressionContainer() && container.parentPath.isJSXAttribute()) {
            const attribute = container.parent.name.name;
            return /^on[A-Z]/.test(attribute) || attribute === 'ref';
          }
          if (container.isCallExpression() && use.listKey === 'arguments') {
            const hook = hookName(container);
            return hook !== null && FREE_CALLBACK_HOOKS.has(hook);
          }
          return false;
        });
      }
      return false;
    }

    function isInside(path, ancestor) {
      for (let at = path; at != null; at = at.parentPath) {
        if (at === ancestor || at.node === ancestor.node) {
          return true;
        }
      }
      return false;
    }

    /**
     * `{...rest}` (or `{...props}`) into an element: the props this function does not declare flow through to it, each
     * with its provenance (`['...', declared]`, expanded at runtime against the props the parent gave).
     */
    function compileRestSpread(element, declared) {
      const entry = siteOf(element);
      if (entry.done.has('...')) {
        return;
      }
      entry.done.add('...');
      entry.entries.push(['...', declared]);
    }

    function compileChildren(element) {
      const entry = siteOf(element);
      if (entry.done.has('children')) {
        return;
      }
      entry.done.add('children');
      const before = new Set(entry.site.props);
      const children = element.get('children').filter(child => child.isJSXExpressionContainer() && !child.get('expression').isJSXEmptyExpression());
      try {
        if (children.length !== 1 || element.get('children').some(child => child.isJSXElement())) {
          throw new Unbindable('children mixed with elements');
        }
        entry.entries.push(['children', program(children[0].get('expression'), entry.site)]);
        succeed(newProps(entry.site, before));
      } catch (error) {
        if (!(error instanceof Unbindable)) {
          throw error;
        }
        const reason = 'the children of <' + elementName(element) + '> are ' + error.message + ' at ' + where(element);
        fail(newProps(entry.site, before), reason);
        children.forEach(child => allPropsIn(child).forEach(prop => fail([prop], reason)));
      }
    }

    /**
     * `return cond ? <A/> : <B/>` in a row function: a cell renders one root, so every item of the cell's type must
     * take the same branch. The conditions are registered with the cell when it renders (`choice`); JS checks each item
     * against them and makes a type whose items differ a values-mode type.
     */
    function compileRowChoice(expression) {
      expression = unwrap(expression);
      if (expression.node.loomRowChoice === true) {
        return;
      }
      expression.node.loomRowChoice = true;
      const tests = [];
      const collect = branch => {
        branch = unwrap(branch);
        if (branch.isConditionalExpression()) {
          tests.push(branch.get('test'));
          collect(branch.get('consequent'));
          collect(branch.get('alternate'));
        } else if (branch.isLogicalExpression()) {
          tests.push(branch.get('left'));
          collect(branch.get('right'));
        }
      };
      collect(expression);
      const site = newSite();
      const conds = [];
      try {
        for (const test of tests) {
          if (touches(test)) {
            conds.push(program(test, site));
          }
        }
      } catch (error) {
        if (!(error instanceof Unbindable)) {
          throw error;
        }
        const reason = 'the row function chooses its root by ' + error.message + ', which cannot be checked per item at ' + where(expression);
        tests.forEach(test => allPropsIn(test).forEach(prop => fail([prop], reason)));
        return;
      }
      if (conds.length === 0) {
        return;
      }
      const label = tests.filter(test => touches(test)).map(test => '`' + code(test) + '`').join(', ');
      succeed(site.props);
      lateRewrites.push(() => {
        const check = t.callExpression(runtime('choice'), [
          t.cloneNode(lpId),
          hoist(['arr', ...conds]),
          t.arrayExpression(site.vals.map(v => t.cloneNode(v, true))),
          t.arrayExpression(site.sigs.map(v => t.cloneNode(v, true))),
          t.stringLiteral(label),
        ]);
        expression.replaceWith(t.sequenceExpression([t.logicalExpression('&&', guard(site), check), expression.node]));
      });
    }

    /** `return cond ? <A/> : <B/>` in a component: both render in a cell, each with its visibility. */
    function compileRootChoice(expression) {
      expression = unwrap(expression);
      if (expression.node.loomRootChoice === true) {
        return;
      }
      expression.node.loomRootChoice = true;
      const site = newSite();
      try {
        let branches;
        if (expression.isConditionalExpression()) {
          branches = [
            [false, expression.get('consequent')],
            [true, expression.get('alternate')],
          ];
        } else if (expression.isLogicalExpression() && expression.node.operator === '&&') {
          branches = [[false, expression.get('right')]];
        } else {
          throw new Unbindable('a root chosen by `' + code(expression) + '`');
        }
        const test = expression.isConditionalExpression() ? expression.get('test') : expression.get('left');
        const cond = program(test, site);
        const elements = [];
        for (const [negate, branch] of branches) {
          const inner = unwrap(branch);
          if (inner.isNullLiteral()) {
            continue;
          }
          if (!inner.isJSXElement()) {
            throw new Unbindable('a root branch that is not one element');
          }
          elements.push({element: inner, cond: negate ? ['!', cond] : cond});
        }
        succeed(site.props);
        const shown = [];
        for (const {element, cond: branchCond} of elements) {
          siteOf(element).show = {cond: branchCond, site};
          siteOf(element).root = true;
          shown.push(t.jsxExpressionContainer(element.node));
        }
        const dynamic = dynamicTest(cond, site);
        rewrites.push(() => {
          const original = t.cloneNode(expression.node, true);
          shown.forEach(foldInCell);
          expression.replaceWith(t.conditionalExpression(dynamic, t.jsxFragment(t.jsxOpeningFragment(), t.jsxClosingFragment(), shown), original));
          safeBranch(expression.get('consequent'), null);
        });
      } catch (error) {
        if (!(error instanceof Unbindable)) {
          throw error;
        }
        const reason = 'the root is ' + error.message + ' at ' + where(expression);
        fail(site.props, reason);
        allPropsIn(expression).forEach(prop => fail([prop], reason));
      }
    }

    // ---- Signals

    function addOption(call, key, value) {
      const args = call.node.arguments;
      if (args.length === 0) {
        args.push(t.identifier('undefined'));
      }
      if (args.length === 1) {
        args.push(t.objectExpression([]));
      }
      if (!t.isObjectExpression(args[1])) {
        args[1] = t.objectExpression([t.spreadElement(args[1])]);
      }
      args[1].properties.push(t.objectProperty(t.identifier(key), value));
    }

    function compileSignalInit(call) {
      if (call.node.loomInitDone === true) {
        return;
      }
      call.node.loomInitDone = true;
      const site = newSite();
      try {
        const prog = program(call.get('arguments')[0], site);
        succeed(site.props);
        addOption(call, 'loomInit', t.conditionalExpression(guard(site), t.callExpression(runtime('prog'), [t.cloneNode(lpId), hoist(prog), t.arrayExpression(site.vals), t.arrayExpression(site.sigs)]), t.identifier('undefined')));
      } catch (error) {
        if (!(error instanceof Unbindable)) {
          throw error;
        }
        fail(site.props, 'a signal starts from ' + error.message + ' at ' + where(call));
      }
    }

    function compileComputed(call) {
      if (call.node.loomProgramDone === true) {
        return;
      }
      call.node.loomProgramDone = true;
      const callback = call.get('arguments')[0];
      if (callback === undefined || !callback.isFunction()) {
        return;
      }
      let body = callback.get('body');
      if (body.isBlockStatement()) {
        const statements = body.get('body');
        if (statements.length !== 1 || !statements[0].isReturnStatement()) {
          return; // not translatable: the runtime reports it for a cell
        }
        body = statements[0].get('argument');
      }
      const site = newSite();
      try {
        const prog = programOverSignals(body, site);
        succeed(site.props);
        addOption(call, 'loomProgram', t.conditionalExpression(guard(site), t.callExpression(runtime('prog'), [t.cloneNode(lpId), hoist(prog), t.arrayExpression(site.vals), t.arrayExpression(site.sigs)]), t.identifier('undefined')));
      } catch (error) {
        if (!(error instanceof Unbindable)) {
          throw error;
        }
        fail(site.props, 'a computed value reads ' + error.message + ' at ' + where(call));
      }
    }

    /** A computed body: `sig.value` reads are the signal itself (`program` reads them so). */
    function programOverSignals(path, site) {
      return program(path, site);
    }

    // Call sites of every signal hook in this function get their id.
    fn.traverse({
      Function(inner) {
        if (inner.node.loomListBound === true || isSeparate(inner)) {
          inner.skip();
        }
      },
      CallExpression(call) {
        if (loomHook(call) === null || call.node.loomIdDone === true) {
          return;
        }
        call.node.loomIdDone = true;
        const loc = call.node.loc;
        const file = nodePath.basename(state.file.opts.filename || 'unknown');
        addOption(call, 'loomId', t.stringLiteral(file + ':' + (loc ? loc.start.line + ':' + loc.start.column : String(ctx.sites++))));
        if (loomHook(call) === 'useLoomComputed') {
          compileComputed(call);
        }
      },
    });

    // ---- Root elements: their visibility comes from the parent (`__show`), and a component says it has a root.

    let hasRoot = false;
    for (const root of roots) {
      if (!root || !root.node) {
        continue;
      }
      const inner = unwrap(root);
      const collect = path => {
        path = unwrap(path);
        if (path.isJSXElement()) {
          siteOf(path).root = true;
          hasRoot = true;
        } else if (path.isConditionalExpression()) {
          collect(path.get('consequent'));
          collect(path.get('alternate'));
        } else if (path.isLogicalExpression()) {
          collect(path.get('right'));
        } else if (path.isJSXFragment()) {
          for (const child of path.get('children')) {
            if (child.isJSXElement()) {
              collect(child);
            } else if (child.isJSXExpressionContainer()) {
              collect(child.get('expression'));
            }
          }
        }
      };
      collect(inner);
    }

    // ---- Props getter: a prop reaches a view through JS the programs cannot express (a helper call,
    // an object built up statement by statement, a spread, `useMemo`). The function's render, without its hooks and
    // its element tree, becomes a getter: per item it returns the props of each element that reads props. JS runs it
    // for each item while sending fields (never while scrolling); native binds the values like any other field.

    // `...rest` spread into elements flows through (`compileRestSpread`); any other use of it needs a getter.
    const restUses = restReferences();
    const restSpread = restUses.length > 0 && restUses.every(ref => ref.parentPath.isJSXSpreadAttribute() && ref.getFunctionParent() === fn);
    if (restSpread) {
      for (const ref of restUses) {
        compileRestSpread(ref.parentPath.parentPath.parentPath, [...props.locals.values()]);
      }
    }
    const needsGetter = [...verdicts].some(([prop, verdict]) => typeof verdict === 'string' && !hookProps.has(prop)) || (restUses.length > 0 && !restSpread);

    function restReferences() {
      if (props.rest === null) {
        return [];
      }
      const restBinding = scope.getBinding(props.rest);
      return restBinding !== undefined ? restBinding.referencePaths : [];
    }
    if (needsGetter && process.env.LOOM_LISTBIND_DEBUG) {
      // eslint-disable-next-line no-console
      console.log('[listBind] getter for ' + (name || 'a function') + ':', [...verdicts].filter(entry => typeof entry[1] === 'string'), restUses.length > 0 && !restSpread ? 'rest used' : '');
    }
    if (needsGetter && !usesSignals(fn)) {
      const plan = planGetter();
      if (plan !== null) {
        emitGetter(plan);
        return;
      }
    }

    function restForwarded() {
      if (props.rest === null) {
        return false;
      }
      const restBinding = scope.getBinding(props.rest);
      return restBinding !== undefined && restBinding.referencePaths.length > 0;
    }

    function isHookName(name) {
      return name != null && (/^use[A-Z0-9]/.test(name) || name === 'use');
    }

    function containsJsx(path) {
      if (path.isJSXElement() || path.isJSXFragment()) {
        return true;
      }
      let found = false;
      path.traverse({
        JSXElement(inner) {
          found = true;
          inner.stop();
        },
        JSXFragment(inner) {
          found = true;
          inner.stop();
        },
      });
      return found;
    }

    /**
     * The elements of one returned tree, in order, each with the conditions it renders under (`{test, negate}`), and
     * the conditionals that choose elements. Null when the tree has elements the getter cannot follow (a `.map`, an
     * element passed as a prop, an element built elsewhere).
     */
    function sitesOf(rootPath) {
      const sites = [];
      const choices = [];
      let ok = true;
      const visitExpression = (path, conds, container) => {
        path = unwrap(path);
        if (path.isJSXElement() || path.isJSXFragment()) {
          visit(path, conds);
          return;
        }
        if (path.isConditionalExpression() && (containsJsx(path.get('consequent')) || containsJsx(path.get('alternate')))) {
          if (containsJsx(path.get('test'))) {
            ok = false;
            return;
          }
          choices.push({path, container});
          visitExpression(path.get('consequent'), conds.concat([{test: path.get('test'), negate: false}]), null);
          visitExpression(path.get('alternate'), conds.concat([{test: path.get('test'), negate: true}]), null);
          return;
        }
        if (path.isLogicalExpression() && path.node.operator === '&&' && containsJsx(path.get('right'))) {
          if (containsJsx(path.get('left'))) {
            ok = false;
            return;
          }
          choices.push({path, container});
          visitExpression(path.get('right'), conds.concat([{test: path.get('left'), negate: false}]), null);
          return;
        }
        if (containsJsx(path)) {
          ok = false; // elements made by a call, a `.map`, a nested function
        }
      };
      const visit = (path, conds) => {
        if (path.isJSXElement()) {
          for (const attribute of path.get('openingElement.attributes')) {
            if (containsJsx(attribute)) {
              ok = false; // an element passed as a prop is rendered by the child
            }
          }
          sites.push({element: path, conds});
        }
        for (const child of path.get('children')) {
          if (child.isJSXElement() || child.isJSXFragment()) {
            visit(child, conds);
          } else if (child.isJSXExpressionContainer() && !child.get('expression').isJSXEmptyExpression()) {
            visitExpression(child.get('expression'), conds, child);
          }
        }
      };
      visitExpression(rootPath, [], null);
      return ok ? {sites, choices} : null;
    }

    /** Which props each binding of the function derives from (a local is tainted by what its values read). */
    function taintOfFunction() {
      const taint = new Map(); // Binding -> Set(prop | '*')
      const add = (binding, set) => {
        if (binding == null || set.size === 0) {
          return false;
        }
        let current = taint.get(binding);
        if (current === undefined) {
          current = new Set();
          taint.set(binding, current);
        }
        const before = current.size;
        set.forEach(prop => current.add(prop));
        return current.size !== before;
      };
      for (const [local, prop] of props.locals) {
        add(scope.getBinding(local), new Set([prop]));
      }
      if (props.rest !== null) {
        add(scope.getBinding(props.rest), new Set(['*']));
      }
      const objectBinding = props.object !== null ? scope.getBinding(props.object) : undefined;
      // The rest of the props (`function C({a, ...rest})`) is read like the props object: `rest.x` is the prop `x`, and
      // `const {x, y: z} = rest` gives `x` and `z` one prop each. Only the whole object, passed or spread, is every prop.
      const restBinding = props.rest !== null ? scope.getBinding(props.rest) : undefined;
      const isPropsObject = binding => binding !== undefined && (binding === objectBinding || binding === restBinding);
      const propsIn = path => {
        const out = new Set();
        const check = inner => {
          if (!inner.isIdentifier()) {
            return;
          }
          const binding = inner.scope.getBinding(inner.node.name);
          if (binding === undefined) {
            return;
          }
          if (isPropsObject(binding)) {
            const parent = inner.parentPath;
            if ((parent.isMemberExpression() || parent.isOptionalMemberExpression()) && parent.node.object === inner.node && !parent.node.computed) {
              out.add(parent.node.property.name);
            } else {
              out.add('*');
            }
            return;
          }
          const set = taint.get(binding);
          if (set !== undefined) {
            set.forEach(prop => out.add(prop));
          }
        };
        if (path.isIdentifier()) {
          check(path);
        }
        path.traverse({
          Identifier(inner) {
            if (inner.isReferencedIdentifier()) {
              check(inner);
            }
          },
        });
        return out;
      };
      // Sources: declarations, reassignments, and member writes or method calls on a local (`o.x = v`, `o.push(v)`).
      const sources = [];
      fn.traverse({
        VariableDeclarator(declarator) {
          const init = declarator.get('init');
          if (!init.node) {
            return;
          }
          const id = declarator.get('id');
          if (id.isObjectPattern() && init.isIdentifier() && isPropsObject(init.scope.getBinding(init.node.name))) {
            // `const {x, y: z, ...more} = props`: `x` and `z` are one prop each; a default, a nested pattern or the
            // rest stays every prop.
            for (const property of id.get('properties')) {
              const value = property.isObjectProperty() ? property.get('value') : null;
              const key = property.isObjectProperty() && !property.node.computed ? property.node.key : null;
              const keyName = key && (t.isIdentifier(key) ? key.name : t.isStringLiteral(key) ? key.value : null);
              if (keyName != null && value.isIdentifier()) {
                add(declarator.scope.getBinding(value.node.name), new Set([keyName]));
              } else {
                for (const name of Object.keys(property.getBindingIdentifiers())) {
                  add(declarator.scope.getBinding(name), new Set(['*']));
                }
              }
            }
            return;
          }
          for (const name of Object.keys(declarator.getBindingIdentifiers())) {
            sources.push({binding: declarator.scope.getBinding(name), from: init});
          }
        },
        AssignmentExpression(assignment) {
          let left = assignment.get('left');
          while (left.isMemberExpression()) {
            left = left.get('object');
          }
          for (const name of left.isIdentifier() ? [left.node.name] : Object.keys(left.getBindingIdentifiers())) {
            sources.push({binding: assignment.scope.getBinding(name), from: assignment.get('right')});
          }
        },
        CallExpression(call) {
          const callee = call.get('callee');
          if (callee.isMemberExpression()) {
            let object = callee.get('object');
            while (object.isMemberExpression()) {
              object = object.get('object');
            }
            if (object.isIdentifier()) {
              for (const argument of call.get('arguments')) {
                sources.push({binding: call.scope.getBinding(object.node.name), from: argument});
              }
            }
          }
        },
      });
      for (let changed = true; changed; ) {
        changed = false;
        for (const source of sources) {
          if (source.binding != null && add(source.binding, propsIn(source.from))) {
            changed = true;
          }
        }
      }
      return propsIn;
    }

    function planGetter() {
      // The returned trees: the cell renders one; the getter returns the props of that one's sites for any item, and
      // which return it took (an item that takes another makes the type a values-mode type, at runtime).
      const jsxRoots = roots.filter(root => root && root.node && containsJsx(root));
      if (jsxRoots.length === 0) {
        return null;
      }
      for (const root of roots) {
        if (root && root.node && !jsxRoots.includes(root)) {
          const node = unwrap(root).node;
          if (!(t.isNullLiteral(node) || t.isBooleanLiteral(node) || (t.isIdentifier(node) && node.name === 'undefined'))) {
            return null;
          }
        }
      }
      if (rootChoiceFree && jsxRoots.some(root => unwrap(root).isConditionalExpression() || unwrap(root).isLogicalExpression())) {
        return null; // a row function's root choice is decided by the item type (`choice`), not a getter
      }
      const trees = jsxRoots.map(root => sitesOf(root));
      if (trees.some(tree => tree === null)) {
        return null;
      }
      const tree = {sites: [], choices: []};
      trees.forEach((one, r) => {
        one.sites.forEach(site => tree.sites.push({...site, r}));
        tree.choices.push(...one.choices);
      });
      // Elements anywhere else in the function (a `.map`, a const element) are not followed.
      let outside = false;
      fn.traverse({
        JSXElement(element) {
          if (!tree.sites.some(site => site.element.node === element.node)) {
            outside = true;
            element.stop();
          }
        },
      });
      if (outside) {
        return null;
      }
      const propsIn = taintOfFunction();
      const hooks = [];
      fn.traverse({
        CallExpression(call) {
          if (call.getFunctionParent() === fn && isHookName(hookName(call))) {
            hooks.push(call);
          }
        },
      });
      let unfollowable = false;
      const sites = tree.sites.map(site => {
        const element = site.element;
        const tainted = new Set();
        let spread = false;
        for (const attribute of element.get('openingElement.attributes')) {
          if (attribute.isJSXSpreadAttribute()) {
            if (propsIn(attribute.get('argument')).size > 0) {
              spread = true;
            }
            continue;
          }
          const name = attribute.node.name.name;
          if (name === 'key' || name === 'ref' || name === 'loomBind' || name === 'loomProps' || /^on[A-Z]/.test(name)) {
            continue;
          }
          if (attribute.node.value != null && propsIn(attribute.get('value')).size > 0) {
            tainted.add(name);
          }
        }
        const children = element.get('children').filter(rendersSomething);
        const isText = child => child.isJSXText() || (child.isJSXExpressionContainer() && !containsJsx(child.get('expression')));
        const tainting = child => child.isJSXExpressionContainer() && propsIn(child.get('expression')).size > 0;
        // The text a native text node shows: the leading run of text children (`{m.text}<Spacer/>`). Item text after
        // an element would be a second text node, which a binding does not write: the getter does not apply.
        let run = children.findIndex(child => !isText(child));
        run = run < 0 ? children.length : run;
        if (children.slice(run).some(child => isText(child) && tainting(child))) {
          unfollowable = true;
        }
        const textChildren = run > 0;
        const textTainted = textChildren && children.slice(0, run).some(tainting);
        return {element, conds: site.conds, r: site.r, tainted, spread, textChildren, textTainted, textRun: run, host: hostKind(element)};
      });
      if (unfollowable) {
        return null;
      }
      // Another return (`if (item.hidden) return null`): the root is shown only for items the getter returns sites for.
      const nullable = roots.some(other => other && other.node && !jsxRoots.includes(other));
      return {jsxRoots, tree, sites, hooks, propsIn, nullable};
    }

    function emitGetter(plan) {
      // The classification's rewrites (programs, visibilities) do not apply: the getter replaces them.
      rewrites.length = 0;
      lateRewrites.length = 0;
      ctx.hoisted.length = hoistedBefore;
      const lpH = scope.generateUidIdentifier('lpH');
      const lpG = scope.generateUidIdentifier('lpG');
      const hParam = scope.generateUidIdentifier('h');
      const isRootSite = site => {
        let at = unwrap(plan.jsxRoots[site.r]);
        const roots = [];
        const collect = path => {
          path = unwrap(path);
          if (path.isJSXElement()) {
            roots.push(path.node);
          } else if (path.isConditionalExpression()) {
            collect(path.get('consequent'));
            collect(path.get('alternate'));
          } else if (path.isLogicalExpression()) {
            collect(path.get('right'));
          } else if (path.isJSXFragment()) {
            for (const child of path.get('children')) {
              if (child.isJSXElement()) {
                collect(child);
              } else if (child.isJSXExpressionContainer()) {
                collect(child.get('expression'));
              }
            }
          }
        };
        collect(at);
        return roots.includes(site.element.node);
      };

      // The getter: the function's own body (copied before the render below is changed), its hooks replaced.
      const bodyNode = t.isBlockStatement(fn.node.body) ? t.cloneNode(fn.node.body, true) : t.blockStatement([t.returnStatement(t.cloneNode(fn.node.body, true))]);
      const params = fn.node.params;
      const paramClone = params.length > 0 ? t.cloneNode(params[0], true) : t.identifier('_props');
      if (params.length > 1) {
        // forwardRef's `ref`: not data, never bound.
        bodyNode.body.unshift(t.variableDeclaration('const', [t.variableDeclarator(t.cloneNode(params[1], true), t.nullLiteral())]));
      }
      const getterNode = t.arrowFunctionExpression([paramClone, t.cloneNode(hParam)], bodyNode);

      // What the getter starts from: this render's props (the item props are replaced per item).
      let statics;
      if (props.object !== null) {
        statics = t.identifier(props.object);
      } else if (params.length === 0) {
        statics = t.objectExpression([]);
      } else {
        const properties = [];
        for (const [local, prop] of props.locals) {
          properties.push(t.objectProperty(t.stringLiteral(prop), t.identifier(local)));
        }
        if (props.rest !== null) {
          properties.push(t.spreadElement(t.identifier(props.rest)));
        }
        statics = t.objectExpression(properties);
      }

      // Hooks: memo values are computed per item, effects do not run, any other hook's value is the cell's. Whether
      // that holds is checked at runtime, per item: the getter computes the hook's arguments for the item and compares
      // them with the ones the cell's render passed (`hv`); only arguments that differ make the type a values-mode
      // type. A hook called with a spread argument cannot be compared argument by argument and keeps the static rule
      // (any item prop that reaches it).
      const hookKinds = plan.hooks.map(call => {
        const name = hookName(call);
        if (name === 'useMemo' || name === 'useCallback') {
          return {kind: name, name};
        }
        if (FREE_CALLBACK_HOOKS.has(name) || name === 'useDebugValue') {
          return {kind: 'none', name};
        }
        if (resultOnlyInFunctions(call)) {
          // Its value reaches no view: unused, or read only inside handlers and effects (the catch-up render runs the
          // row with its own item before an event, and effects run in the cell's render). Item arguments are free.
          return {kind: 'keep', name, props: [], compared: false};
        }
        const used = new Set();
        for (const argument of call.get('arguments')) {
          plan.propsIn(argument).forEach(prop => used.add(prop));
        }
        const compared = call.node.arguments.every(argument => !t.isSpreadElement(argument));
        return {kind: 'keep', name, props: compared ? [] : [...used], compared};
      });
      const hookInfo = hookKinds.map(kind => (kind.kind === 'keep' ? [kind.name, kind.props] : null));

      // Render side: each kept hook's value is recorded for the getter.
      plan.hooks.forEach((call, i) => {
        if (hookKinds[i].kind === 'keep') {
          if (hookKinds[i].compared) {
            call.node.arguments = call.get('arguments').map((argument, j) => {
              const names = captureList(argument, fn);
              const recorded = [t.cloneNode(lpH), t.numericLiteral(i), t.numericLiteral(j), argument.node];
              if (names !== null) {
                recorded.push(capturesNode(names));
              }
              return t.callExpression(runtime('ka'), recorded);
            });
          }
          call.replaceWith(t.callExpression(runtime('keep'), [t.cloneNode(lpH), t.numericLiteral(i), call.node]));
          call.skip();
        }
      });

      // Render side: elements that read props get the getter's bindings; every branch of a choice renders in a cell.
      plan.sites.forEach((site, k) => {
        const root = isRootSite(site);
        const conditional = site.conds.length > 0 || (root && plan.nullable);
        if (site.tainted.size === 0 && !site.spread && !site.textTainted && !conditional && !root) {
          return;
        }
        const flags = (conditional ? 1 : 0) | (root ? 2 : 0);
        const guardG = t.binaryExpression('!==', t.cloneNode(lpG), t.identifier('undefined'));
        let call;
        if (site.host !== null) {
          call = t.callExpression(runtime('gb'), [t.cloneNode(lpG), t.numericLiteral(k), t.numericLiteral(flags)]);
        } else {
          const type = elementTypeExpression(site.element.node.openingElement.name);
          if (type === null) {
            return;
          }
          const names = t.arrayExpression([...site.tainted].map(name => t.stringLiteral(name)).concat(site.textTainted ? [t.stringLiteral('children')] : []));
          call = t.callExpression(runtime('glp'), [t.cloneNode(lpG), t.numericLiteral(k), type, t.numericLiteral(flags), names]);
        }
        attachLoom(site.element, site.host !== null ? 'loomBind' : 'loomProps', t.conditionalExpression(guardG, call, t.identifier('undefined')));
        if (site.host === 'Text' && site.textTainted) {
          // The leading text run becomes one raw text child, the one native writes (React shows the same string);
          // the elements after it stay.
          const children = site.element.get('children').filter(rendersSomething);
          if (site.textRun > 1 || children.length > site.textRun) {
            const values = children.slice(0, site.textRun).map(child => (child.isJSXText() ? t.stringLiteral(t.react.buildChildren({children: [child.node]})[0].value) : t.cloneNode(child.node.expression, true)));
            site.element.node.children = [t.jsxExpressionContainer(t.callExpression(runtime('text'), [t.arrayExpression(values)]))].concat(children.slice(site.textRun).map(child => child.node));
          }
        }
      });
      // Choices: in a cell (`_lpG` defined) every branch renders; the getter says which is shown for an item.
      const inCell = () => t.binaryExpression('!==', t.cloneNode(lpG), t.identifier('undefined'));
      for (const choice of plan.tree.choices.slice().reverse()) {
        const path = choice.path;
        if (!path.node) {
          continue;
        }
        const branches = path.isConditionalExpression()
          ? [
              [path.node.test, false, path.node.consequent],
              [path.node.test, true, path.node.alternate],
            ]
          : [[path.node.left, false, path.node.right]];
        const shown = branches
          .filter(([, , branch]) => !(t.isNullLiteral(branch) || t.isBooleanLiteral(branch) || (t.isIdentifier(branch) && branch.name === 'undefined')))
          .map(([test, negate, branch]) => ({test: t.cloneNode(test, true), negate, branch}));
        if (choice.container !== null && choice.container.node) {
          const original = t.cloneNode(path.node, true);
          const containers = shown.map(({test, negate, branch}) =>
            t.jsxExpressionContainer(t.conditionalExpression(t.logicalExpression('||', inCell(), negate ? t.unaryExpression('!', test) : test), branch, t.nullLiteral())),
          );
          if (path.isConditionalExpression()) {
            keepOutsideCell(containers, path.node.consequent, path.node.alternate, original, inCell);
          }
          choice.container.replaceWithMultiple(containers);
        } else {
          const original = t.cloneNode(path.node, true);
          shown.forEach(({branch}) => foldInCell(branch));
          const all = t.jsxFragment(t.jsxOpeningFragment(), t.jsxClosingFragment(), shown.map(({branch}) => (t.isJSXElement(branch) || t.isJSXFragment(branch) ? branch : t.jsxExpressionContainer(branch))));
          path.replaceWith(t.conditionalExpression(inCell(), all, original));
        }
      }

      // The getter's own body: its hooks, and its returned tree replaced by the props of each site.
      declareProvenance(fn, props, lpId);
      const body = t.isBlockStatement(fn.node.body) ? fn.get('body') : null;
      if (body === null) {
        fn.get('body').replaceWith(t.blockStatement([t.returnStatement(fn.node.body)]));
      }
      const declarations = [
        t.variableDeclaration('const', [t.variableDeclarator(lpH, t.conditionalExpression(t.binaryExpression('!==', t.cloneNode(lpId), t.identifier('undefined')), t.arrayExpression([]), t.identifier('undefined')))]),
        t.variableDeclaration('const', [
          t.variableDeclarator(
            lpG,
            t.conditionalExpression(
              t.binaryExpression('!==', t.cloneNode(lpId), t.identifier('undefined')),
              t.callExpression(runtime('getter'), [t.cloneNode(lpId), t.stringLiteral(getterId()), getterNode, statics, t.cloneNode(lpH), t.valueToNode(hookInfo)]),
              t.identifier('undefined'),
            ),
          ),
        ]),
      ];
      const statements = fn.get('body.body');
      const afterLp = statements.length > 0 && statements[0].isVariableDeclaration() && t.isIdentifier(statements[0].node.declarations[0].id) && statements[0].node.declarations[0].id.name === lpId.name ? 1 : 0;
      const inserted = afterLp === 1 ? statements[0].insertAfter(declarations) : fn.get('body').unshiftContainer('body', declarations);
      const getterPath = inserted[1].get('declarations.0.init.consequent.arguments.2');
      transformGetter(getterPath, plan, hookKinds, hParam);

      const bindable = {__root: true, __getter: true};
      for (const prop of props.locals.values()) {
        bindable[prop] = true;
      }
      markFunction(fn, bindable, ctx);
      ctx.used = true;
    }

    function getterId() {
      const loc = fn.node.loc;
      const file = nodePath.basename(state.file.opts.filename || 'unknown');
      return file + ':' + (loc ? loc.start.line + ':' + loc.start.column : String(ctx.sites++));
    }

    /**
     * Whether a hook's value is never read by the render itself: the call is a statement of its own, or every
     * variable it is stored in (`const x = useX()`, `const {a, b} = useX()`) is read only inside functions the
     * component defines (handlers, effect bodies, callbacks).
     */
    function resultOnlyInFunctions(call) {
      const parent = call.parentPath;
      if (parent.isExpressionStatement()) {
        return true;
      }
      if (!parent.isVariableDeclarator() || call.key !== 'init') {
        return false;
      }
      const names = Object.keys(parent.getBindingIdentifiers());
      for (const name of names) {
        const binding = parent.scope.getBinding(name);
        if (binding === undefined || binding.constantViolations.length > 0) {
          return false;
        }
        for (const ref of binding.referencePaths) {
          const owner = ref.getFunctionParent();
          if (owner === null || owner === fn) {
            return false; // read while rendering
          }
        }
      }
      return true;
    }

    // An inline callback passed to a compared hook is new on every render. What it computes depends only on the
    // component's own variables it captures: their values stand in for it when the getter compares an item's
    // arguments with the render's. Null for anything else (compared by identity).
    function captureList(argument, owner) {
      if (!argument.isArrowFunctionExpression() && !argument.isFunctionExpression()) {
        return null;
      }
      const names = new Set();
      let followable = true;
      argument.traverse({
        ThisExpression() {
          followable = false;
        },
        Identifier(id) {
          if (id.node.name === 'arguments' && argument.isFunctionExpression()) {
            followable = false;
          }
          if (!id.isReferencedIdentifier()) {
            return;
          }
          const binding = id.scope.getBinding(id.node.name);
          if (binding === undefined || binding.path.findParent(parent => parent === argument) != null) {
            return; // a global, or declared inside the callback
          }
          if (binding.path.findParent(parent => parent === owner) != null) {
            names.add(id.node.name);
          }
        },
      });
      return followable ? [...names].sort() : null;
    }

    function capturesNode(names) {
      return t.objectExpression([t.objectProperty(t.identifier('$c'), t.arrayExpression(names.map(name => t.identifier(name))))]);
    }

    // Whether `path` is still the node its parent holds: replacing an outer call leaves the paths of what was inside it stale.
    function attachedTo(path) {
      const parent = path.parentPath;
      if (path.removed || parent === null) {
        return false;
      }
      const holder = path.listKey != null ? parent.node[path.listKey] : parent.node;
      return holder === path.container && holder[path.key] === path.node;
    }

    function transformGetter(getterPath, plan, hookKinds, hParam) {
      // Hooks, in the same order as the render's.
      const hooks = [];
      getterPath.traverse({
        CallExpression(call) {
          if (call.getFunctionParent() === getterPath && isHookName(hookName(call))) {
            hooks.push(call);
          }
        },
      });
      hooks.forEach((call, i) => {
        if (!attachedTo(call)) {
          return; // inside the arguments of a hook call replaced before it
        }
        const kind = hookKinds[i] !== undefined ? hookKinds[i].kind : 'keep';
        const first = call.node.arguments[0];
        if (kind === 'none') {
          call.replaceWith(t.identifier('undefined'));
        } else if (kind === 'useMemo') {
          call.replaceWith(first != null ? t.callExpression(first, []) : t.identifier('undefined'));
        } else if (kind === 'useCallback') {
          call.replaceWith(first != null ? first : t.identifier('undefined'));
        } else if (hookKinds[i] !== undefined && hookKinds[i].compared) {
          // The cell's value, once the item's arguments are the ones the cell's render passed.
          const args = call.get('arguments').map(argument => {
            const names = captureList(argument, getterPath);
            return names !== null ? capturesNode(names) : argument.node;
          });
          call.replaceWith(t.callExpression(runtime('hv'), [t.cloneNode(hParam), t.numericLiteral(i), t.arrayExpression(args)]));
        } else {
          call.replaceWith(t.memberExpression(t.cloneNode(hParam), t.numericLiteral(i), true));
        }
      });
      // The returned trees: the props of each site that reads props (null for a site not shown for the item), and
      // which return it is (`$r`).
      const returns = [];
      getterPath.traverse({
        Function(inner) {
          inner.skip();
        },
        ReturnStatement(ret) {
          if (ret.node.argument != null && containsJsx(ret.get('argument'))) {
            returns.push(ret.get('argument'));
          }
        },
      });
      if (returns.length !== plan.jsxRoots.length) {
        return;
      }
      let offset = 0;
      const replacements = [];
      returns.forEach((root, r) => {
        const tree = sitesOf(root);
        const count = plan.sites.filter(site => site.r === r).length;
        if (tree === null || tree.sites.length !== count) {
          offset += count;
          return;
        }
        const properties = [];
        if (returns.length > 1) {
          properties.push(t.objectProperty(t.stringLiteral('$r'), t.numericLiteral(r)));
        }
        tree.sites.forEach((site, i) => {
          const k = offset + i;
          const info = plan.sites[k];
          const attrs = [];
          for (const attribute of site.element.node.openingElement.attributes) {
            if (t.isJSXSpreadAttribute(attribute)) {
              if (info.spread) {
                attrs.push(t.spreadElement(t.cloneNode(attribute.argument, true)));
              }
              continue;
            }
            const name = attribute.name.name;
            if (!info.tainted.has(name)) {
              continue;
            }
            const value = attribute.value == null ? t.booleanLiteral(true) : t.cloneNode(t.isJSXExpressionContainer(attribute.value) ? attribute.value.expression : attribute.value, true);
            attrs.push(t.objectProperty(t.stringLiteral(name), value));
          }
          if (info.textTainted) {
            const parts = site.element.get('children')
              .filter(rendersSomething)
              .map(child => child.node)
              .filter((child, i, all) => all.slice(0, i + 1).every(one => t.isJSXText(one) || (t.isJSXExpressionContainer(one) && !t.isJSXElement(one.expression) && !t.isJSXFragment(one.expression))))
              .map(child => (t.isJSXText(child) ? t.stringLiteral(t.react.buildChildren({children: [child]})[0].value) : t.cloneNode(child.expression, true)));
            const text = t.callExpression(runtime('text'), [t.arrayExpression(parts)]);
            attrs.push(t.objectProperty(t.stringLiteral(info.host === 'Text' ? 'text' : 'children'), text));
          }
          let value = t.objectExpression(attrs);
          if (site.conds.length > 0) {
            let test = null;
            for (const cond of site.conds) {
              const one = cond.negate ? t.unaryExpression('!', t.cloneNode(cond.test.node, true)) : t.cloneNode(cond.test.node, true);
              test = test === null ? one : t.logicalExpression('&&', test, one);
            }
            value = t.conditionalExpression(test, value, t.nullLiteral());
          }
          properties.push(t.objectProperty(t.stringLiteral('s' + k), value));
        });
        offset += count;
        replacements.push([root, t.objectExpression(properties)]);
      });
      for (const [root, value] of replacements) {
        root.replaceWith(value);
      }
    }

    // ---- Emit: `loomBind` on host elements, `loomProps` on components (on the element nodes, wherever they are now).

    let emitted = false;
    for (const entry of elementSites.values()) {
      const element = entry.element;
      const host = hostKind(element);
      const entries = entry.entries.slice();
      const site = entry.site;
      if (entry.show !== null) {
        // The visibility's values and signals join this element's site.
        const offsetVals = site.vals.length;
        const offsetSigs = site.sigs.length;
        site.vals.push(...entry.show.site.vals.map(value => t.cloneNode(value, true)));
        site.sigs.push(...entry.show.site.sigs.map(value => t.cloneNode(value, true)));
        site.signals.push(...entry.show.site.signals);
        const cond = shiftIndices(entry.show.cond, offsetVals, offsetSigs);
        entries.push(host !== null ? ['style.display', ['?', cond, ['l', 'flex'], ['l', 'none']]] : ['__show', cond]);
      }
      if (entries.length === 0 && !entry.root) {
        continue;
      }
      const args = [t.cloneNode(lpId), hoist(entries), t.arrayExpression(site.vals), t.arrayExpression(site.sigs)];
      let call;
      if (host !== null) {
        args.push(t.numericLiteral(entry.root ? 1 : 0));
        call = t.callExpression(runtime('hb'), args);
      } else {
        const type = elementTypeExpression(element.node.openingElement.name);
        if (type === null) {
          continue;
        }
        args.push(type, t.numericLiteral(entry.root ? 1 : 0));
        call = t.callExpression(runtime('lp'), args);
      }
      const value = t.conditionalExpression(guard(site), call, t.identifier('undefined'));
      attachLoom(element, host !== null ? 'loomBind' : 'loomProps', value);
      emitted = true;
    }

    for (const rewrite of rewrites) {
      rewrite();
    }
    for (const rewrite of lateRewrites) {
      rewrite();
    }
    emitted = emitted || lateRewrites.length > 0;

    // ---- The function: its provenance (`_lp`) and what it says about its props.

    const bindable = {};
    for (const [prop, verdict] of verdicts) {
      bindable[prop] = verdict;
    }
    if (props.rest !== null && !restSpread) {
      const restBinding = scope.getBinding(props.rest);
      if (restBinding !== undefined && restBinding.referencePaths.length > 0) {
        bindable['*'] = 'its other props are passed on as `...' + props.rest + '` at ' + where(fn);
      }
    }
    for (const prop of props.defaults) {
      if (bindable[prop] === true) {
        bindable[prop] = 'the prop `' + prop + '` has a default value at ' + where(fn);
      }
    }
    if (hasRoot) {
      bindable.__root = true;
    }
    if (!emitted && Object.keys(bindable).length === 0) {
      return;
    }
    declareProvenance(fn, props, lpId);
    markFunction(fn, bindable, ctx);
    ctx.used = true;
  }

  function shiftIndices(node, vals, sigs) {
    if (!Array.isArray(node)) {
      return node;
    }
    if (node[0] === 'v') {
      return ['v', node[1] + vals];
    }
    if (node[0] === 'a') {
      return ['a', node[1], node[2] + vals];
    }
    if (node[0] === 'g') {
      return ['g', node[1] + sigs];
    }
    if (node[0] === 'fn' || node[0] === 'fnm') {
      return node.map((part, i) => (i === 1 ? part + vals : i === 0 ? part : shiftIndices(part, vals, sigs)));
    }
    return node.map((part, i) => (i === 0 ? part : shiftIndices(part, vals, sigs)));
  }

  function declareProvenance(fn, props, lpId) {
    const param = fn.get('params')[0];
    if (param !== undefined && param.isObjectPattern()) {
      const properties = param.node.properties;
      const property = t.objectProperty(t.identifier('loomProps'), t.cloneNode(lpId));
      const rest = properties.findIndex(p => t.isRestElement(p));
      if (rest >= 0) {
        properties.splice(rest, 0, property);
      } else {
        properties.push(property);
      }
      return;
    }
    const init = param !== undefined && param.isIdentifier() ? t.memberExpression(t.identifier(param.node.name), t.identifier('loomProps')) : t.identifier('undefined');
    const declaration = t.variableDeclaration('const', [t.variableDeclarator(t.cloneNode(lpId), init)]);
    if (!t.isBlockStatement(fn.node.body)) {
      fn.get('body').replaceWith(t.blockStatement([declaration, t.returnStatement(fn.node.body)]));
    } else {
      fn.get('body').unshiftContainer('body', declaration);
    }
  }

  function markFunction(fn, bindable, ctx) {
    let value = t.valueToNode(bindable);
    const ctxRt = fn.hub.file.loomListRt;
    const mark = target => t.callExpression(t.memberExpression(t.cloneNode(ctxRt), t.identifier('mark')), [target, value]);
    if (fn.isFunctionDeclaration() && fn.node.id != null) {
      const statement = fn.parentPath.isExportNamedDeclaration() || fn.parentPath.isExportDefaultDeclaration() ? fn.parentPath : fn;
      statement.insertAfter(t.expressionStatement(mark(t.identifier(fn.node.id.name))));
      return;
    }
    if (fn.parentPath.isVariableDeclarator() && t.isIdentifier(fn.parent.id) && fn.parentPath.parentPath.parentPath.isProgram()) {
      fn.parentPath.parentPath.insertAfter(t.expressionStatement(mark(t.identifier(fn.parent.id.name))));
      return;
    }
    if (fn.isClassMethod() || fn.isObjectMethod()) {
      return;
    }
    // An inline function is marked on every render of its parent: the descriptor is one shared constant.
    const id = ctx.program.scope.generateUidIdentifier('loomB');
    ctx.hoisted.push(t.variableDeclaration('const', [t.variableDeclarator(id, value)]));
    value = id;
    fn.replaceWith(mark(fn.node));
    fn.skip();
  }

  /**
   * A hook call's options are `cond ? {loomInit, loomId, ...literals} : undefined`-shaped. Outside a list the condition
   * is false: the static part is one object shared by every call of that site, so a render allocates nothing for it.
   */
  function shareHookOptions(path, ctx) {
    const shared = [];
    path.traverse({
      CallExpression(call) {
        const node = call.node;
        if (node.loomIdDone !== true || node.loomShared === true) {
          return;
        }
        const options = node.arguments[1];
        if (!t.isObjectExpression(options)) {
          return;
        }
        let init = null;
        const rest = [];
        for (const property of options.properties) {
          if (!t.isObjectProperty(property) || property.computed || !(t.isIdentifier(property.key) || t.isStringLiteral(property.key))) {
            return;
          }
          const key = t.isIdentifier(property.key) ? property.key.name : property.key.value;
          if (key === 'loomInit') {
            init = property;
          } else if (t.isStringLiteral(property.value) || t.isNumericLiteral(property.value) || t.isBooleanLiteral(property.value)) {
            rest.push(property);
          } else {
            return;
          }
        }
        if (init === null || !t.isConditionalExpression(init.value) || !t.isIdentifier(init.value.alternate, {name: 'undefined'})) {
          return;
        }
        node.loomShared = true;
        const id = path.scope.generateUidIdentifier('loomO');
        shared.push(t.variableDeclaration('const', [t.variableDeclarator(id, t.objectExpression(rest.map(p => t.cloneNode(p))))]));
        node.arguments[1] = t.conditionalExpression(
          init.value.test,
          t.objectExpression([...rest, t.objectProperty(t.identifier('loomInit'), init.value.consequent)]),
          id,
        );
      },
    });
    ctx.hoisted.push(...shared);
  }

  /**
   * Consecutive `const a = useLoomSignal(x, o)` statements of a component become one hook call that makes them all:
   * one ref and one list-scope read instead of one each per signal. Production only: development keeps one call per
   * signal, so devtools names it.
   */
  function mergeSignalHooks(path, ctx) {
    path.traverse({
      Function(fn) {
        if (isWidgetFunction(fn) || isJestMockFactory(fn)) {
          fn.skip();
        }
      },
      BlockStatement(block) {
        if (!block.parentPath.isFunction()) {
          return;
        }
        let statements = block.get('body');
        let i = 0;
        while (i < statements.length) {
          const run = [];
          let kind = null;
          for (let j = i; j < statements.length; j++) {
            const statement = statements[j];
            if (!statement.isVariableDeclaration() || statement.node.declarations.length !== 1 || (kind !== null && statement.node.kind !== kind)) {
              break;
            }
            const declarator = statement.get('declarations.0');
            const init = declarator.get('init');
            if (!declarator.get('id').isIdentifier() || !init.isCallExpression() || loomHook(init) !== 'useLoomSignal') {
              break;
            }
            const args = init.node.arguments;
            if (args.length !== 2 || args.some(arg => t.isSpreadElement(arg) || t.isArgumentPlaceholder(arg))) {
              break;
            }
            kind = statement.node.kind;
            run.push(declarator);
          }
          if (run.length < 2) {
            i += Math.max(run.length, 1);
            continue;
          }
          const id = path.scope.generateUidIdentifier('loomS');
          const call = t.callExpression(
            t.memberExpression(t.cloneNode(ctx.rt), t.identifier('signals')),
            run.flatMap(declarator => declarator.node.init.arguments),
          );
          statements[i].insertBefore(t.variableDeclaration('const', [t.variableDeclarator(id, call)]));
          run.forEach((declarator, k) => {
            declarator.node.init = t.memberExpression(t.cloneNode(id), t.numericLiteral(k), true);
            declarator.node.init.loomKnownSignal = true;
          });
          statements = block.get('body');
          i += run.length + 1;
        }
      },
    });
  }

  return {
    programEnter(path, state) {
      // A production bundle compiles cell bindings only in the files a LoomList cell can render (babel/rowIndex.js).
      const env = state.file.opts.envName || process.env.BABEL_ENV || process.env.NODE_ENV;
      if (env === 'production' && !require('./rowIndex').inCellScope(state.file.opts.filename)) {
        return;
      }
      const ctx = {program: path, state, hoisted: [], rt: path.scope.generateUidIdentifier('loomList'), used: false, sites: 0};
      state.file.loomListRt = ctx.rt;
      const functions = [];
      path.traverse({
        Function(fn) {
          if (isWidgetFunction(fn) || isJestMockFactory(fn)) {
            fn.skip();
            return;
          }
          functions.push(fn);
        },
      });
      // Innermost first: a row function nested in a screen is compiled before the screen walks past it.
      for (let i = functions.length - 1; i >= 0; i--) {
        const fn = functions[i];
        if (!fn.removed && fn.node) {
          compileFunction(fn, ctx);
        }
      }
      if (!ctx.used) {
        return;
      }
      shareHookOptions(path, ctx);
      if (process.env.NODE_ENV !== 'development') {
        mergeSignalHooks(path, ctx);
      }
      path.unshiftContainer('body', [
        t.variableDeclaration('const', [t.variableDeclarator(ctx.rt, t.callExpression(t.identifier('require'), [t.stringLiteral(RUNTIME)]))]),
        ...ctx.hoisted,
      ]);
    },
    programExit() {},
    jsxElement() {},
  };
};
