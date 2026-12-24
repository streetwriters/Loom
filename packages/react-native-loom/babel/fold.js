'use strict';

/**
 * The `fold` feature. A tree is JSX rooted at a host element (`View` or `Text` imported from 'react-native', or a
 * component the plugin knows is native) whose elements are nodes:
 *   - `View` and `Text` of React Native;
 *   - a native component: a module binding to `requireNativeComponent('Name')` or `codegenNativeComponent('Name')`,
 *     in this module or exported by a relative import (`nativeNameOf`). It takes children like a View;
 *   - any other component of module scope, as a leaf (no children): resolved once, at the first render (see
 *     LoomBlockRuntime `bindTypes`). A string there is a native component and the node is one of the tree's host
 *     nodes; anything else is rendered as an element at its place.
 * For each outermost tree with at least two nodes, the plugin
 *   - hoists one descriptor to module scope: `const _loomD1 = _loom.define([...], () => [View, Text, ...components])`,
 *     with the static props baked in and the module's own names for the components (read once at runtime, see `types`);
 *   - replaces the JSX with `_loom.block(_loomD1, key, [dynamic values], [holes])`.
 * Children that are not nodes (a component with children, a fragment, any expression) are holes: they stay as they were
 * and become the block's direct React children. Anything the plugin cannot decide leaves the JSX untouched:
 * spread props, props `View` rewrites (aria-*, id, ...), props `Text` handles itself (accessibility, press, selection),
 * a string child of a View, a key below the root, and the elements around a component that React keeps when one tree
 * replaces another (switches.js). In development each such tree is reported with its reason and
 * file:line (LoomBlockRuntime `fallback`).
 *
 * Text: static string children are baked in; a dynamic child of a Text is a text slot (a string, a number or a
 * signal, which the block binds; the runtime renders the tree unfolded for the rare value that is an element), a signal the plugin can see
 * (`useLoomSignal`, `useLoomComputed`) is a signal slot, an element, an array or a `children` is a hole. The native
 * props of a Text are mapped by Text.js `loomBlockTextProps`: once for a Text whose props are all static, otherwise
 * when a dynamic prop changes.
 */
// react-native/Libraries/Renderer/loom/LoomBlockRuntime, under a Loom name (runtime/blocks.js): no deep react-native
// import in app code.
const RUNTIME = 'react-native-loom/runtime/blocks';

// The props View.js rewrites (its VIEW_OWN_PROPS) and the one with a development wrapper: those Views stay unfolded,
// where the JSX runtime applies the same mapping.
const REWRITTEN = new Set([
  'accessibilityState', 'accessibilityValue', 'aria-busy', 'aria-checked', 'aria-disabled', 'aria-expanded', 'aria-hidden',
  'aria-label', 'aria-labelledby', 'aria-live', 'aria-modal', 'aria-selected', 'aria-valuemax', 'aria-valuemin',
  'aria-valuenow', 'aria-valuetext', 'id', 'tabIndex', 'experimental_onSafeAreaInsetsChange',
]);

// The props TextImpl handles itself and `loomBlockTextProps` does not (Text.js TEXT_IMPL_OWN_PROPS minus the ones it
// passes on): a Text that has one stays a real Text, a hole.
const TEXT_OWN = new Set([
  'accessible', 'accessibilityLabel', 'accessibilityRole', 'accessibilityState', 'aria-busy', 'aria-checked',
  'aria-disabled', 'aria-expanded', 'aria-hidden', 'aria-label', 'aria-live', 'aria-selected', 'disabled', 'onLongPress',
  'onPress', 'onPressIn', 'onPressOut', 'onResponderGrant', 'onResponderMove', 'onResponderRelease',
  'onResponderTerminate', 'onResponderTerminationRequest', 'onStartShouldSetResponder', 'pressRetentionOffset',
  'selectable', 'selectionColor', 'suppressHighlighting', 'children',
]);
// The Pressable props that need the component itself: a ripple (its hooks and view commands) and the test override.
const PRESSABLE_OWN = new Set(['android_ripple', 'testOnly_pressed', 'children']);
const SIGNAL_HOOKS = new Set(['useLoomSignal', 'useLoomComputed']);
const NATIVE_FACTORIES = new Set(['requireNativeComponent', 'codegenNativeComponent']);
const ROW_WRAPPERS = new Set(['memo', 'forwardRef']);
const SOURCE_EXTENSIONS = ['.js', '.jsx', '.ts', '.tsx'];
const PLATFORMS = ['', '.android', '.ios', '.native'];

const fs = require('fs');
const nodePath = require('path');

// file -> {mtime, names}: what a module exports as native components (`nativeExports`).
const nativeExportCache = new Map();

module.exports = function foldFeature(api, settings = {}) {
  const t = api.types;
  const development = api.env() !== 'production';
  const noAnimated = require('./noAnimated')(t);

  /**
   * A host element that stays an element: when its props are proven to hold no Animated node, it is wrapped in
   * `proven(...)`, and the renderer skips their walk (LoomAnimated.js).
   */
  function markProven(path, fold) {
    if (path.node.loomProven === true || !noAnimated.provable(path)) {
      return;
    }
    path.node.loomProven = true;
    fold.proven = true;
    const call = t.callExpression(t.memberExpression(t.identifier(fold.rt), t.identifier('proven')), [path.node]);
    path.replaceWith(path.parentPath.isJSXElement() || path.parentPath.isJSXFragment() ? t.jsxExpressionContainer(call) : call);
  }

  function importedFrom(path, name, source) {
    const binding = path.scope.getBinding(name);
    if (binding === undefined || binding.kind !== 'module') {
      return null;
    }
    const spec = binding.path;
    if (!spec.isImportSpecifier() || spec.parent.source.value !== source) {
      return null;
    }
    return spec.node.imported.name || spec.node.imported.value;
  }

  function unwrap(node) {
    while (
      node != null &&
      (t.isTSAsExpression(node) || t.isTSSatisfiesExpression(node) || t.isTypeCastExpression(node) || t.isTSNonNullExpression(node) || t.isParenthesizedExpression(node))
    ) {
      node = node.expression;
    }
    return node;
  }

  /**
   * 'Name' for `requireNativeComponent('Name')`, `codegenNativeComponent('Name', ...)` or
   * `NativeComponentRegistry.get('Name', ...)`, else null.
   */
  function nativeNameOfCall(node) {
    node = unwrap(node);
    if (!t.isCallExpression(node)) {
      return null;
    }
    const callee = node.callee;
    const name = t.isIdentifier(callee) ? callee.name : t.isMemberExpression(callee) && t.isIdentifier(callee.property) ? callee.property.name : null;
    const registry = name === 'get' && t.isIdentifier(callee.object, {name: 'NativeComponentRegistry'});
    const arg = node.arguments[0];
    return (NATIVE_FACTORIES.has(name) || registry) && t.isStringLiteral(arg) ? arg.value : null;
  }

  /** A module's AST: Babel's parser, then Hermes' for the Flow it does not read (React Native's own sources). */
  function parseModule(file) {
    let source;
    try {
      source = fs.readFileSync(file, 'utf8');
    } catch (error) {
      return null;
    }
    const typescript = /\.tsx?$/.test(file);
    try {
      return require('@babel/parser').parse(source, {sourceType: 'module', plugins: typescript ? ['jsx', 'typescript'] : ['jsx', 'flow']});
    } catch (error) {
      if (typescript) {
        return null;
      }
    }
    try {
      return require('hermes-parser').parse(source, {babel: true, sourceType: 'module'});
    } catch (error) {
      return null; // not typed here: the runtime still reads the component
    }
  }

  /** `{default, named}` native names a module exports, read from its top-level statements. */
  function readNativeExports(file) {
    const names = {default: null, named: Object.create(null)};
    const ast = parseModule(file);
    if (ast === null) {
      return names;
    }
    const locals = Object.create(null);
    const declare = declaration => {
      if (t.isVariableDeclaration(declaration)) {
        for (const declarator of declaration.declarations) {
          if (t.isIdentifier(declarator.id)) {
            locals[declarator.id.name] = nativeNameOfCall(declarator.init);
          }
        }
      }
    };
    for (const statement of ast.program.body) {
      declare(statement);
      if (t.isExportNamedDeclaration(statement) && statement.declaration != null) {
        declare(statement.declaration);
      }
    }
    for (const statement of ast.program.body) {
      if (t.isExportDefaultDeclaration(statement)) {
        const value = unwrap(statement.declaration);
        names.default = t.isIdentifier(value) ? locals[value.name] || null : nativeNameOfCall(value);
      } else if (t.isExportNamedDeclaration(statement)) {
        if (statement.declaration != null && t.isVariableDeclaration(statement.declaration)) {
          for (const declarator of statement.declaration.declarations) {
            if (t.isIdentifier(declarator.id)) {
              names.named[declarator.id.name] = locals[declarator.id.name];
            }
          }
        }
        if (statement.source == null) {
          for (const specifier of statement.specifiers) {
            if (t.isExportSpecifier(specifier) && t.isIdentifier(specifier.local)) {
              const exported = t.isIdentifier(specifier.exported) ? specifier.exported.name : specifier.exported.value;
              names.named[exported] = locals[specifier.local.name] || null;
              if (exported === 'default') {
                names.default = names.named[exported];
              }
            }
          }
        }
      } else if (
        t.isExpressionStatement(statement) &&
        t.isAssignmentExpression(statement.expression) &&
        t.isMemberExpression(statement.expression.left) &&
        t.isIdentifier(statement.expression.left.object, {name: 'module'}) &&
        t.isIdentifier(statement.expression.left.property, {name: 'exports'})
      ) {
        const value = unwrap(statement.expression.right);
        names.default = t.isIdentifier(value) ? locals[value.name] || null : nativeNameOfCall(value);
      }
    }
    return names;
  }

  function nativeExports(file) {
    let mtime;
    try {
      mtime = fs.statSync(file).mtimeMs;
    } catch (error) {
      return null;
    }
    const cached = nativeExportCache.get(file);
    if (cached !== undefined && cached.mtime === mtime) {
      return cached.names;
    }
    const names = readNativeExports(file);
    nativeExportCache.set(file, {mtime, names});
    return names;
  }

  /** The path of a module without its extension and platform (`a/B.android.js` -> `a/B`), or null. */
  function moduleBase(source, from) {
    if (source.startsWith('.')) {
      return nodePath.resolve(nodePath.dirname(from), source);
    }
    let file;
    try {
      file = require.resolve(source, {paths: [nodePath.dirname(from)]});
    } catch (error) {
      return null; // a module only Metro resolves (a platform file without a plain one, an alias): not typed here
    }
    return file.replace(/(\.(android|ios|native))?\.(js|jsx|ts|tsx)$/, '');
  }

  /**
   * The native name an import binding names, when every platform variant of its module exports the same native
   * component under that name; else null. Only a hint: the runtime reads the component itself (`bindTypes`).
   */
  function importedNativeName(binding, state) {
    const spec = binding.path;
    const source = spec.parent.source.value;
    const from = state.file.opts.filename;
    if (typeof source !== 'string' || typeof from !== 'string' || source === 'react-native') {
      return null;
    }
    const exported = spec.isImportDefaultSpecifier() ? 'default' : spec.isImportSpecifier() ? spec.node.imported.name || spec.node.imported.value : null;
    if (exported === null) {
      return null;
    }
    const base = moduleBase(source, from);
    if (base === null) {
      return null;
    }
    let found = null;
    for (const platform of PLATFORMS) {
      for (const extension of SOURCE_EXTENSIONS) {
        const names = nativeExports(base + platform + extension);
        if (names === null) {
          continue;
        }
        const name = exported === 'default' ? names.default : names.named[exported] || null;
        if (name === null || (found !== null && found !== name)) {
          return null;
        }
        found = name;
      }
    }
    return found;
  }

  /** The native name a module-scope binding is known to hold, or null. */
  function nativeNameOf(binding, state) {
    if (binding.kind === 'module') {
      return importedNativeName(binding, state);
    }
    if ((binding.kind === 'const' || binding.kind === 'let' || binding.kind === 'var') && binding.path.isVariableDeclarator()) {
      return nativeNameOfCall(binding.path.node.init);
    }
    return null;
  }

  /** A binding of module scope that is never reassigned: the runtime reads it once, where JSX reads it per render. */
  function isModuleScope(binding) {
    return binding !== undefined && binding.scope.path.isProgram() && binding.constant;
  }

  /**
   * What an element is to the fold: `{kind: 'View' | 'Text'}`, `{kind: 'native', name, ref}`, `{kind: 'component',
   * ref}` or null (a hole). `ref` is the expression the module names the component by (an identifier, or a member
   * expression such as `Animated.View`), read by the runtime at the first render.
   */
  function classify(path, state) {
    const name = path.node.openingElement.name;
    if (t.isJSXIdentifier(name)) {
      const imported = importedFrom(path, name.name, 'react-native');
      if (imported === 'View' || imported === 'Text') {
        return {kind: imported};
      }
      if (imported === 'Pressable') {
        return {kind: 'Pressable', ref: name.name};
      }
      if (!/^[A-Z]/.test(name.name)) {
        return null;
      }
      const binding = path.scope.getBinding(name.name);
      if (!isModuleScope(binding)) {
        return null;
      }
      const native = nativeNameOf(binding, state);
      return {kind: native !== null ? 'native' : 'component', name: native, ref: name.name};
    }
    if (t.isJSXMemberExpression(name)) {
      let root = name;
      while (t.isJSXMemberExpression(root)) {
        root = root.object;
      }
      if (!t.isJSXIdentifier(root) || !isModuleScope(path.scope.getBinding(root.name))) {
        return null;
      }
      const parts = [];
      for (let at = name; t.isJSXMemberExpression(at); at = at.object) {
        parts.unshift(at.property.name);
      }
      parts.unshift(root.name);
      return {kind: 'component', name: null, ref: parts.join('.')};
    }
    return null;
  }

  /** A node that is a host element for sure (it may take children and counts for the tree). */
  function isHost(info) {
    return info !== null && info.kind !== 'component';
  }

  function refExpression(ref) {
    const parts = ref.split('.');
    let expression = t.identifier(parts[0]);
    for (let i = 1; i < parts.length; i++) {
      expression = t.memberExpression(expression, t.identifier(parts[i]));
    }
    return expression;
  }

  /** The index of a component in the `types` thunk (after View and Text). */
  function refIndex(ctx, ref) {
    let index = ctx.refs.indexOf(ref);
    if (index < 0) {
      index = ctx.refs.length;
      ctx.refs.push(ref);
    }
    return index + 2;
  }

  /** Whether the element has children JSX keeps (whitespace between lines does not count). */
  function hasChildren(path) {
    return path.node.children.some(child => {
      if (t.isJSXText(child)) {
        return t.react.buildChildren({children: [child]}).length !== 0;
      }
      return !(t.isJSXExpressionContainer(child) && t.isJSXEmptyExpression(child.expression));
    });
  }

  /** Whether the expression is a signal the plugin can see: a `const` bound to `useLoomSignal(...)` or `useLoomComputed(...)`. */
  function isKnownSignal(path, node) {
    if (!t.isIdentifier(node)) {
      return false;
    }
    const binding = path.scope.getBinding(node.name);
    // `const` is `var` once the preset's block scoping has run, so a binding that is never reassigned counts too.
    if (binding === undefined || (binding.kind !== 'const' && !(binding.kind === 'var' && binding.constant)) || !binding.path.isVariableDeclarator()) {
      return false;
    }
    const init = binding.path.node.init;
    if (t.isMemberExpression(init) && init.loomKnownSignal === true) {
      return true; // a signal made by a merged `useLoomSignals` call (babel/listBind.js)
    }
    return (
      t.isCallExpression(init) &&
      t.isIdentifier(init.callee) &&
      SIGNAL_HOOKS.has(importedFrom(binding.path, init.callee.name, 'react-native-loom'))
    );
  }

  /**
   * A prop value that can never be a signal (nor hold one): a function, JSX or a computed primitive. `onScroll`,
   * `onTouchStart` and `onPointerMove` can hold a native source (a callable), so only an inline function rules them out.
   */
  function neverSignal(name, node) {
    return (
      name === 'ref' ||
      name === 'loomBind' || // list-binding provenance: a record or undefined, never a signal
      (/^on[A-Z]/.test(name) && name !== 'onScroll' && name !== 'onTouchStart' && name !== 'onPointerMove') ||
      t.isFunction(node) ||
      t.isJSXElement(node) ||
      t.isTemplateLiteral(node) ||
      t.isBinaryExpression(node) ||
      t.isUnaryExpression(node)
    );
  }

  /** Whether the expression, used as a child of a Text, is an element or a list rather than a string. */
  function looksLikeElements(node) {
    let found = node.extra?.loomElements === true;
    const visit = inner => {
      if (found || inner === null || typeof inner !== 'object') {
        return;
      }
      if (t.isJSXElement(inner) || t.isJSXFragment(inner)) {
        found = true;
        return;
      }
      if (t.isFunction(inner)) {
        return;
      }
      if (t.isCallExpression(inner) && t.isMemberExpression(inner.callee) && t.isIdentifier(inner.callee.property) && /^(map|filter|flatMap|concat|slice)$/.test(inner.callee.property.name)) {
        found = true;
        return;
      }
      if ((t.isIdentifier(inner) && inner.name === 'children') || (t.isMemberExpression(inner) && t.isIdentifier(inner.property) && inner.property.name === 'children')) {
        found = true;
        return;
      }
      for (const key of t.VISITOR_KEYS[inner.type] || []) {
        const child = inner[key];
        if (Array.isArray(child)) {
          child.forEach(visit);
        } else {
          visit(child);
        }
      }
    };
    visit(node);
    return found;
  }

  /**
   * Whether a child expression of a Pressable renders elements and never a function (a function child is called with
   * the pressed state, which only the component does): elements, lists of them, and branches between them.
   */
  function elementsOnly(node) {
    if (t.isJSXElement(node) || t.isJSXFragment(node) || t.isNullLiteral(node) || t.isBooleanLiteral(node) || (t.isIdentifier(node) && node.name === 'undefined')) {
      return true;
    }
    if (t.isConditionalExpression(node)) {
      return elementsOnly(node.consequent) && elementsOnly(node.alternate);
    }
    if (t.isLogicalExpression(node)) {
      return node.operator === '&&' ? elementsOnly(node.right) : elementsOnly(node.left) && elementsOnly(node.right);
    }
    return t.isCallExpression(node) && t.isMemberExpression(node.callee) && t.isIdentifier(node.callee.property) && /^(map|flatMap|filter)$/.test(node.callee.property.name);
  }

  /** A static style that carries `userSelect` needs the selectable text component: not a folded node. */
  function hasUserSelect(node) {
    if (t.isArrayExpression(node)) {
      return node.elements.some(element => element !== null && hasUserSelect(element));
    }
    return (
      t.isObjectExpression(node) &&
      node.properties.some(prop => t.isObjectProperty(prop) && ((t.isIdentifier(prop.key) && prop.key.name === 'userSelect') || (t.isStringLiteral(prop.key) && prop.key.value === 'userSelect')))
    );
  }

  /** A value the compiler can bake in: literals, and objects and arrays of them. */
  function isStatic(node) {
    if (t.isStringLiteral(node) || t.isNumericLiteral(node) || t.isBooleanLiteral(node) || t.isNullLiteral(node)) {
      return true;
    }
    if (t.isUnaryExpression(node) && node.operator === '-' && t.isNumericLiteral(node.argument)) {
      return true;
    }
    if (t.isTemplateLiteral(node) && node.expressions.length === 0) {
      return true;
    }
    if (t.isArrayExpression(node)) {
      return node.elements.every(element => element !== null && isStatic(element));
    }
    if (t.isObjectExpression(node)) {
      return node.properties.every(
        prop => t.isObjectProperty(prop) && !prop.computed && (t.isIdentifier(prop.key) || t.isStringLiteral(prop.key)) && isStatic(prop.value),
      );
    }
    return false;
  }

  function valueCall(ctx, name, index) {
    return t.callExpression(t.memberExpression(t.identifier(ctx.rt), t.identifier(name)), [t.numericLiteral(index)]);
  }

  /** Adds a dynamic value; returns its `s(n)` slot expression. */
  function addValue(ctx, node, name) {
    ctx.items.push({kind: 'v', node});
    return valueCall(ctx, name || 's', ctx.values++);
  }

  /**
   * Describes one View or Text element. Returns `{spec, handled}` (the node array AST), or `{reason}` when it cannot
   * be a node. `ctx` collects the dynamic values and the holes of the whole tree.
   */
  function describe(path, ctx, isRoot, info) {
    const element = path.node;
    const kind = info.kind;
    const isText = kind === 'Text';
    const isPressable = kind === 'Pressable';
    const isView = kind === 'View';
    if (isText || isView) {
      // The module's own name for the component: `define` checks at runtime that it is still React Native's.
      const local = element.openingElement.name.name;
      if (ctx.locals[kind] === undefined) {
        ctx.locals[kind] = local;
      } else if (ctx.locals[kind] !== local) {
        return {reason: 'two names for ' + kind};
      }
    } else if (kind === 'component' && hasChildren(path)) {
      return {reason: 'children of a component'};
    }
    const props = [];
    let handled = false;
    let bound = false;
    let key = null;
    for (const attribute of element.openingElement.attributes) {
      if (t.isJSXSpreadAttribute(attribute)) {
        return {reason: 'spread props'};
      }
      if (!t.isJSXIdentifier(attribute.name)) {
        return {reason: 'a namespaced prop name'};
      }
      const name = attribute.name.name;
      if (name === '__self' || name === '__source') {
        continue; // development metadata the JSX transform adds itself
      }
      if (isPressable && PRESSABLE_OWN.has(name)) {
        return {reason: 'the prop "' + name + '" is handled by Pressable'};
      }
      if (isText ? TEXT_OWN.has(name) : isView && REWRITTEN.has(name)) {
        return {reason: 'the prop "' + name + '" is ' + (isText ? 'handled' : 'rewritten') + ' by ' + (isText ? 'Text' : 'View')};
      }
      let value = attribute.value;
      if (value !== null && t.isJSXExpressionContainer(value)) {
        if (t.isJSXEmptyExpression(value.expression)) {
          return {reason: 'an empty prop value'};
        }
        value = value.expression;
      }
      if (name === 'key') {
        if (!isRoot) {
          return {reason: 'a key below the root'};
        }
        key = value === null ? t.booleanLiteral(true) : value;
        continue;
      }
      if (name === 'ref' || /^on[A-Z]/.test(name)) {
        handled = true;
      }
      if (isText && name === 'style' && value !== null && hasUserSelect(value)) {
        return {reason: 'a Text style with userSelect'};
      }
      let slot;
      if (value === null) {
        slot = t.booleanLiteral(true);
      } else if (!t.isJSXElement(value) && !t.isJSXFragment(value) && isStatic(value)) {
        slot = value;
      } else {
        slot = addValue(ctx, value);
        if (isKnownSignal(path, value) || !neverSignal(name, value)) {
          bound = true;
        }
      }
      props.push(t.objectProperty(t.isValidIdentifier(name, false) ? t.identifier(name) : t.stringLiteral(name), slot));
    }
    const children = [];
    const kids = path.get('children');
    for (let i = 0; i < kids.length; i++) {
      const child = kids[i];
      const node = child.node;
      if (t.isJSXSpreadChild(node)) {
        return {reason: 'a spread child'};
      }
      if (t.isJSXText(node)) {
        const cleaned = t.react.buildChildren({children: [node]});
        if (cleaned.length === 0) {
          continue; // whitespace between lines: JSX drops it
        }
        if (!isText) {
          return {reason: 'a string child of a ' + (isView ? 'View' : 'native component')};
        }
        children.push(cleaned[0]);
        continue;
      }
      if (t.isJSXExpressionContainer(node)) {
        const expression = node.expression;
        if (t.isJSXEmptyExpression(expression)) {
          continue;
        }
        if (isPressable && !elementsOnly(expression)) {
          return {reason: 'a Pressable child that may be a function'};
        }
        if (!isText && (t.isStringLiteral(expression) || t.isNumericLiteral(expression) || t.isTemplateLiteral(expression))) {
          return {reason: 'a string child of a ' + (isView ? 'View' : 'native component')};
        }
        if (t.isStringLiteral(expression) || t.isNumericLiteral(expression) || (t.isTemplateLiteral(expression) && expression.expressions.length === 0)) {
          children.push(
            t.isStringLiteral(expression)
              ? t.stringLiteral(expression.value)
              : t.isNumericLiteral(expression)
                ? t.stringLiteral(String(expression.value))
                : t.stringLiteral(expression.quasis[0].value.cooked),
          );
          continue;
        }
        if (isText && (t.isNullLiteral(expression) || t.isBooleanLiteral(expression) || (t.isIdentifier(expression) && expression.name === 'undefined'))) {
          continue; // renders nothing
        }
        if (isText && !looksLikeElements(expression)) {
          if (isKnownSignal(path, expression)) {
            children.push(addValue(ctx, expression, 'ss'));
          } else {
            children.push(addValue(ctx, expression, 'x'));
          }
          continue;
        }
        children.push(addHole(ctx, expression));
        continue;
      }
      const childInfo = t.isJSXElement(node) ? classify(child, ctx.state) : null;
      // A Text holds Texts only: anything else in it is a hole (an inline view keeps the real component).
      if (childInfo !== null && (!isText || childInfo.kind === 'Text')) {
        const mark = {items: ctx.items.length, values: ctx.values, holes: ctx.holes, views: ctx.views, refs: ctx.refs.length};
        const inner = describe(child, ctx, false, childInfo);
        if (inner.reason !== undefined) {
          ctx.items.length = mark.items; // what the failed element collected goes back; the element itself is a hole
          ctx.values = mark.values;
          ctx.holes = mark.holes;
          ctx.views = mark.views;
          ctx.refs.length = mark.refs;
        } else {
          children.push(inner.spec);
          handled = handled || inner.handled;
          ctx.views++;
          continue;
        }
      }
      children.push(addHole(ctx, node)); // a component, a fragment, or an element the plugin cannot decide
    }
    if (kind === 'component') {
      // Resolved at the first render: a native component is a node (with the handle and signal flags of one), anything
      // else an element at this place, whose ref and handlers go to it as props.
      const spec = t.arrayExpression([t.nullLiteral(), t.objectExpression(props), t.arrayExpression([]), t.booleanLiteral(handled), t.numericLiteral(0), t.booleanLiteral(bound), t.numericLiteral(2), t.numericLiteral(refIndex(ctx, info.ref))]);
      return {spec, handled: false, key};
    }
    // A Pressable always handles the touch (its responder props come from its Pressability).
    const needsHandle = isPressable || handled || children.some(child => child.needsHandle === true);
    const parts = [
      t.stringLiteral(isText ? 'RCTText' : isView || isPressable ? 'RCTView' : info.name),
      t.objectExpression(props),
      t.arrayExpression(children),
      t.booleanLiteral(needsHandle),
      isText ? t.stringLiteral('LoomText') : t.numericLiteral(0), // a View's host type is set by the runtime (the native View component)
      t.booleanLiteral(bound),
    ];
    if (isText) {
      parts.push(t.numericLiteral(1));
    } else if (isPressable) {
      parts.push(t.numericLiteral(4), t.numericLiteral(refIndex(ctx, info.ref))); // the runtime checks it is React Native's
    } else if (!isView) {
      parts.push(t.numericLiteral(0), t.numericLiteral(refIndex(ctx, info.ref))); // the runtime reads the component itself
    }
    const spec = t.arrayExpression(parts);
    spec.needsHandle = needsHandle;
    return {spec, handled: needsHandle, key};
  }

  function addHole(ctx, expression) {
    ctx.items.push({kind: 'h', node: expression}); // source order, for the evaluation order (see hoist below)
    return t.callExpression(t.memberExpression(t.identifier(ctx.rt), t.identifier('h')), [t.numericLiteral(ctx.holes++)]);
  }

  /** Whether the tree has a descendant node (a single host element gains nothing from being a block). */
  function hasInnerNode(path, state) {
    let found = false;
    path.traverse({
      JSXElement(inner) {
        if (classify(inner, state) !== null) {
          found = true;
          inner.stop();
        }
      },
    });
    return found;
  }

  /**
   * `() => [View, Text, ...components]` with the module's names for the components (`undefined` for View or Text when
   * the tree does not use it). Read at the first render, after every import of the module resolved: another Babel
   * plugin may have pointed the names at its own components (Unistyles' Program exit rewrites the 'react-native'
   * import), and the runtime then renders the tree unfolded with them.
   */
  function types(locals, refs) {
    const name = kind => (locals[kind] === undefined ? t.identifier('undefined') : t.identifier(locals[kind]));
    return t.arrowFunctionExpression([], t.arrayExpression([name('View'), name('Text'), ...refs.map(refExpression)]));
  }

  function wrapperName(callee) {
    return t.isIdentifier(callee) ? callee.name : t.isMemberExpression(callee) && t.isIdentifier(callee.property) ? callee.property.name : null;
  }

  /**
   * `{name, statement}` when the function is a component of module scope: a capitalized function declaration, or a
   * function assigned to a capitalized const, also through `memo` and `forwardRef`; else null.
   */
  function componentOf(fn) {
    let name = null;
    let statement = null;
    // `memo(fn)`, `forwardRef(fn)` and `memo(forwardRef(fn))` (also as `React.memo`): the mark goes on what the
    // module names; the runtime unwraps it (LoomBlockRuntime `rowOf`).
    let outer = fn;
    while (outer.parentPath.isCallExpression() && outer.parentPath.node.arguments[0] === outer.node && ROW_WRAPPERS.has(wrapperName(outer.parentPath.node.callee))) {
      outer = outer.parentPath;
    }
    if (fn.isFunctionDeclaration() && fn.node.id != null) {
      name = fn.node.id.name;
      statement = fn.parentPath.isExportNamedDeclaration() || fn.parentPath.isExportDefaultDeclaration() ? fn.parentPath : fn;
    } else if (outer.parentPath.isVariableDeclarator() && t.isIdentifier(outer.parent.id)) {
      name = outer.parent.id.name;
      const declaration = outer.parentPath.parentPath;
      statement = declaration.parentPath.isExportNamedDeclaration() ? declaration.parentPath : declaration;
    }
    if (name === null || !/^[A-Z]/.test(name) || !statement.parentPath.isProgram()) {
      return null;
    }
    return {name, statement};
  }

  /**
   * Whether the element is what a component of module scope returns (directly, or as a branch of a conditional): a
   * single host element there is folded too, so the component can be a pure row (a wrapper of one image or one Text).
   */
  function isComponentReturn(path) {
    let at = path;
    while (at.parentPath.isConditionalExpression() && at.parentKey !== 'test') {
      at = at.parentPath;
    }
    let fn = null;
    if (at.parentPath.isReturnStatement()) {
      fn = at.parentPath.getFunctionParent();
    } else if (at.parentPath.isArrowFunctionExpression() && at.parentKey === 'body') {
      fn = at.parentPath;
    }
    return fn !== null && componentOf(fn) !== null;
  }

  /**
   * Whether the element is a branch of a conditional (`a ? <X /> : null`, `a && <X />`): a hole of the tree around it,
   * which a LoomList row joins when it is a block (LoomBlockRuntime `projectHoles`). A single host element there is
   * folded too, so the row stays native.
   */
  function isBranch(path) {
    const parent = path.parentPath;
    return (parent.isConditionalExpression() && path.parentKey !== 'test') || (parent.isLogicalExpression() && path.parentKey === 'right');
  }

  const ARRAY_METHODS = new Set(['map', 'flatMap', 'filter']);
  const CONSUMERS = require('./consumers');

  /** The entry of `consumers.js` for a JSX element that is a React Native component listed there, else null. */
  function consumerOf(element) {
    const name = element.node.openingElement.name;
    let imported = null;
    if (t.isJSXIdentifier(name)) {
      imported = importedFrom(element, name.name, 'react-native');
    } else if (t.isJSXMemberExpression(name) && t.isJSXIdentifier(name.object) && importedFrom(element, name.object.name, 'react-native') === 'Animated') {
      imported = `Animated.${name.property.name}`;
    }
    return imported !== null && Object.prototype.hasOwnProperty.call(CONSUMERS, imported) ? CONSUMERS[imported] : null;
  }

  /** Whether a React Native consumer takes this element's children or this prop without cloning what it is given. */
  function takes(element, prop) {
    const consumer = consumerOf(element);
    if (consumer === null || (prop !== null && !consumer.props.includes(prop))) {
      return false;
    }
    const unless = consumer.unless || [];
    return element.node.openingElement.attributes.every(
      attribute => t.isJSXAttribute(attribute) && !(t.isJSXIdentifier(attribute.name) && unless.includes(attribute.name.name)),
    );
  }

  function takesChildren(element, state) {
    return isHost(classify(element, state)) || takes(element, null);
  }

  function takesProp(attribute) {
    return t.isJSXIdentifier(attribute.node.name) && takes(attribute.parentPath.parentPath, attribute.node.name.name);
  }

  /**
   * Whether the value of the expression at `path` provably goes only to a host element, to a React Native component
   * that renders it, or to React (what a component returns). Anything else (an app or library component, a call, an
   * object, a variable with another use) can read its props or clone it, so the element there stays the real host
   * element, as in React Native, and its own children fold on their own.
   */
  function consumed(path, state, seen = new Set()) {
    let at = path;
    for (;;) {
      const parent = at.parentPath;
      if (parent === null) {
        return false;
      }
      if (parent.isJSXElement()) {
        // A child of a host element is its own fold, whatever becomes of the element around it.
        return takesChildren(parent, state);
      }
      if (parent.isJSXAttribute()) {
        return takesProp(parent);
      }
      if (parent.isJSXExpressionContainer() && parent.parentPath.isJSXAttribute()) {
        return takesProp(parent.parentPath);
      }
      if (
        parent.isJSXFragment() ||
        parent.isJSXExpressionContainer() ||
        parent.isParenthesizedExpression() ||
        parent.isArrayExpression() ||
        parent.isTSAsExpression() ||
        parent.isTSNonNullExpression() ||
        (parent.isConditionalExpression() && at.parentKey !== 'test') ||
        (parent.isLogicalExpression() && at.parentKey === 'right')
      ) {
        at = parent;
        continue;
      }
      if (parent.isCallExpression() && isRuntimeCall(parent, state, 'proven')) {
        at = parent;
        continue;
      }
      if (parent.isCallExpression() && at.listKey === 'arguments' && isRuntimeCall(parent, state, 'block')) {
        return true; // a hole or value of a block: the block's own element goes where the tree's root went
      }
      if (parent.isVariableDeclarator() && at.parentKey === 'init' && t.isIdentifier(parent.node.id)) {
        return usesConsumed(parent.scope.getBinding(parent.node.id.name), state, seen, false);
      }
      let fn = null;
      if (parent.isReturnStatement()) {
        fn = parent.getFunctionParent();
      } else if (parent.isArrowFunctionExpression() && at.parentKey === 'body') {
        fn = parent;
      }
      if (fn === null) {
        return false;
      }
      if (componentOf(fn) !== null || onlyRendered(fn)) {
        return true;
      }
      return functionConsumed(fn, state, seen);
    }
  }

  /**
   * A capitalized function of any scope whose every use is a JSX element name (`<Tree />`): only React calls it, and
   * what it returns goes straight to React.
   */
  function onlyRendered(fn) {
    let name = null;
    let scope = null;
    if (fn.isFunctionDeclaration() && fn.node.id != null) {
      name = fn.node.id.name;
      scope = fn.parentPath.scope;
    } else if (fn.parentPath.isVariableDeclarator() && t.isIdentifier(fn.parent.id) && fn.parentKey === 'init') {
      name = fn.parent.id.name;
      scope = fn.parentPath.scope;
    }
    if (name === null || !/^[A-Z]/.test(name)) {
      return false;
    }
    const binding = scope.getBinding(name);
    return (
      binding !== undefined &&
      binding.constantViolations.length === 0 &&
      binding.referencePaths.length > 0 &&
      binding.referencePaths.every(ref => ref.isJSXIdentifier() && ref.parentPath.isJSXOpeningElement() && ref.key === 'name')
    );
  }

  function isRuntimeCall(call, state, name) {
    const callee = call.node.callee;
    return (
      t.isMemberExpression(callee) &&
      t.isIdentifier(callee.object) &&
      callee.object.name === state.loomFold.rt &&
      t.isIdentifier(callee.property) &&
      callee.property.name === name
    );
  }

  function isListCall(call, fnPath) {
    return (
      call.isCallExpression() &&
      call.node.arguments[0] === fnPath.node &&
      t.isMemberExpression(call.node.callee) &&
      t.isIdentifier(call.node.callee.property) &&
      ARRAY_METHODS.has(call.node.callee.property.name)
    );
  }

  /** Where the value a function returns goes: a render prop of a consumer, a list callback, or its named uses. */
  function functionConsumed(fn, state, seen) {
    const owner = fn.parentPath;
    if (owner.isJSXExpressionContainer() && owner.parentPath.isJSXAttribute()) {
      return takesProp(owner.parentPath);
    }
    if (isListCall(owner, fn)) {
      return consumed(owner, state, seen);
    }
    let binding = null;
    if (fn.isFunctionDeclaration() && fn.node.id != null) {
      binding = fn.parentPath.scope.getBinding(fn.node.id.name);
    } else if (owner.isVariableDeclarator() && t.isIdentifier(owner.node.id)) {
      binding = owner.scope.getBinding(owner.node.id.name);
    }
    return usesConsumed(binding, state, seen, true);
  }

  /** Whether every use of a binding (an element's variable, or a function that returns one) is consumed. */
  function usesConsumed(binding, state, seen, isFunction) {
    if (binding === undefined || binding === null || binding.constantViolations.length !== 0 || binding.referencePaths.length === 0 || seen.has(binding)) {
      return false;
    }
    seen.add(binding);
    return binding.referencePaths.every(ref => {
      const use = ref.parentPath;
      if (isFunction && use.isCallExpression() && use.node.callee === ref.node) {
        return consumed(use, state, seen);
      }
      if (isFunction && isListCall(use, ref)) {
        return consumed(use, state, seen);
      }
      return consumed(ref, state, seen);
    });
  }

  function place(path, state) {
    const loc = path.node.loc;
    const file = (state.file.opts.filename || 'unknown').split('/').slice(-2).join('/');
    return file + ':' + (loc ? loc.start.line : 0);
  }

  const adapterCache = new Map();
  /** Whether Loom's JavaScript adapter for the package runs in this app (its version is one the adapter lists). */
  function adapterRuns(packageName, state) {
    const root = state.file.opts.root || process.cwd();
    if (!adapterCache.has(root)) {
      adapterCache.set(root, require('../lib/jsAdapters').supportedJsAdapters(root));
    }
    return adapterCache.get(root).some(adapter => adapter.package === packageName);
  }

  /**
   * Whether the Unistyles Babel plugin will point this file's View and Text at its own components (it does so in its
   * Program exit, for every file under its `root`, a file that imports it, and the paths and imports it is given). Such
   * a tree always renders unfolded at runtime (`bindTypes`), so it is left as plain JSX: no descriptor, no block.
   */
  function unistylesRewrites(path, state) {
    const plugin = (state.file.opts.plugins || []).find(entry => typeof entry.key === 'string' && entry.key.includes('unistyles'));
    if (plugin === undefined) {
      return false;
    }
    if (adapterRuns('react-native-unistyles', state)) {
      return false; // its `loomHost` keeps the tree folded (adapters/unistyles)
    }
    const options = plugin.options || {};
    const filename = state.file.opts.filename || '';
    const root = state.file.opts.root;
    if (typeof options.root === 'string' && typeof root === 'string' && filename.includes(nodePath.join(root, options.root))) {
      return true;
    }
    const paths = ['react-native-reanimated/src/component', 'react-native-reanimated/lib/module/component'].concat(options.autoProcessPaths || []);
    if (paths.some(entry => filename.includes(nodePath.normalize(entry)))) {
      return true;
    }
    const imports = Array.isArray(options.autoProcessImports) ? options.autoProcessImports : [];
    return path.node.body.some(
      node => node.type === 'ImportDeclaration' && (node.source.value === 'react-native-unistyles' || imports.includes(node.source.value)),
    );
  }

  /**
   * Whether another library creates this file's elements: a JSX import source other than React's (NativeWind and
   * react-native-css, Emotion), or a JSX factory pragma. Its runtime turns props such as `className` into styles when
   * the element is created, which a folded tree never does, so the file keeps plain JSX.
   */
  function elementsOwnedElsewhere(state) {
    const jsxPlugin = /transform-react-jsx(-development)?$/;
    for (const entry of state.file.opts.plugins || []) {
      const source = entry.options && entry.options.importSource;
      if (typeof entry.key === 'string' && jsxPlugin.test(entry.key) && typeof source === 'string' && source !== 'react') {
        return true;
      }
    }
    for (const comment of (state.file.ast && state.file.ast.comments) || []) {
      const pragma = /@jsx(ImportSource|Runtime|Frag)?\s+(\S+)/.exec(comment.value);
      if (pragma !== null && !(pragma[1] === 'ImportSource' && pragma[2] === 'react') && !(pragma[1] === 'Runtime' && pragma[2] === 'automatic')) {
        return true;
      }
    }
    return false;
  }

  return {
    programEnter(path, state) {
      state.loomFold = {descs: [], reports: [], proven: false, rt: path.scope.generateUid('loom'), skip: unistylesRewrites(path, state) || elementsOwnedElsewhere(state)};
    },
    programExit(path, state) {
      const fold = state.loomFold;
      if (fold.descs.length === 0 && fold.reports.length === 0 && !fold.proven) {
        return;
      }
      const decls = [
        t.variableDeclaration('const', [
          t.variableDeclarator(t.identifier(fold.rt), t.callExpression(t.identifier('require'), [t.stringLiteral(RUNTIME)])),
        ]),
      ];
      fold.descs.forEach((entry, index) => {
        decls.push(
          t.variableDeclaration('const', [
            t.variableDeclarator(
              t.identifier(entry.id),
              t.callExpression(
                t.memberExpression(t.identifier(fold.rt), t.identifier('define')),
                development ? [entry.spec, types(entry.locals, entry.refs), t.stringLiteral(entry.place)] : [entry.spec, types(entry.locals, entry.refs)],
              ),
            ),
          ]),
        );
      });
      for (const report of fold.reports) {
        decls.push(
          t.expressionStatement(
            t.callExpression(t.memberExpression(t.identifier(fold.rt), t.identifier('fallback')), [t.stringLiteral(report.reason), t.stringLiteral(report.place)]),
          ),
        );
      }
      path.unshiftContainer('body', decls);
    },
    jsxElement(path, state) {
      if (state.loomFold.skip) {
        return;
      }
      if (path.node.loomProven === true) {
        return;
      }
      const info = classify(path, state);
      if (!isHost(info)) {
        return;
      }
      const fold = state.loomFold;
      if (path.node.extra?.loomUnfolded === true || !consumed(path, state)) {
        markProven(path, fold);
        return;
      }
      const single = !hasInnerNode(path, state);
      const returned = isComponentReturn(path) || isBranch(path);
      if (single && !returned) {
        markProven(path, fold);
        return;
      }
      const ctx = {rt: fold.rt, state, items: [], values: 0, holes: 0, views: 1, locals: {}, refs: []};
      const result = describe(path, ctx, true, info);
      if (result.reason === undefined && ctx.views < 2 && !returned) {
        markProven(path, fold);
        return; // the Views below are inside holes: nothing to absorb here
      }
      if (result.reason !== undefined) {
        if (development && !single) {
          fold.reports.push({reason: result.reason, place: place(path, state)});
        }
        markProven(path, fold);
        return;
      }
      const id = '_loomD' + (fold.descs.length + 1);
      fold.descs.push({id, spec: result.spec, locals: ctx.locals, refs: ctx.refs, place: place(path, state)});
      // Values and holes go in two arrays, but JSX evaluates its expressions in source order. When a value follows a
      // hole, the expressions that are not plain names or literals are evaluated into temporaries first, in order.
      const first = ctx.items.findIndex(item => item.kind === 'h');
      const reordered = first >= 0 && ctx.items.slice(first).some(item => item.kind === 'v');
      const prelude = [];
      const hoist = item => {
        if (!reordered || t.isIdentifier(item.node) || t.isLiteral(item.node) || t.isJSXElement(item.node)) {
          return item.node;
        }
        const temp = path.scope.generateUidIdentifier('v');
        path.scope.push({id: temp});
        prelude.push(t.assignmentExpression('=', t.cloneNode(temp), item.node));
        return t.cloneNode(temp);
      };
      const placed = ctx.items.map(item => ({kind: item.kind, node: hoist(item)}));
      const values = placed.filter(item => item.kind === 'v').map(item => item.node);
      const holes = placed.filter(item => item.kind === 'h').map(item => item.node);
      const call = t.callExpression(t.memberExpression(t.identifier(fold.rt), t.identifier('block')), [
        t.identifier(id),
        result.key === null ? t.identifier('undefined') : result.key,
        values.length === 0 ? t.memberExpression(t.identifier(fold.rt), t.identifier('none')) : t.arrayExpression(values),
        holes.length === 0 ? t.nullLiteral() : t.arrayExpression(holes),
      ]);
      const replacement = prelude.length === 0 ? call : t.sequenceExpression([...prelude, call]);
      // A child or an attribute value of another element is an expression container: the output reads as JSX once printed.
      path.replaceWith(
        path.parentPath.isJSXElement() || path.parentPath.isJSXFragment() || path.parentPath.isJSXAttribute()
          ? t.jsxExpressionContainer(replacement)
          : replacement,
      );
    },
  };
};
