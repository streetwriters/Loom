'use strict';

/**
 * Whether a host element's props can be proven to hold no Animated node, so the renderer skips its props walk
 * (LoomAnimated.js `proven`). Only what the module shows for sure counts:
 *   - primitives: literals, templates, unary, binary and update operators, `typeof`;
 *   - functions (the walk never looks inside one);
 *   - a member of a module-scope `StyleSheet.create({...})` whose styles are provable (React Native freezes them);
 *   - a const whose initializer is provable; a const object literal of primitives that never escapes (only its
 *     members are read, never written);
 *   - `useCallback(fn)`, `useMemo(() => provable)`;
 *   - `a ? b : c` (b and c), `a && b` (b: a falsy `a` is a primitive), `a || b` and `a ?? b` (both), arrays and
 *     objects of provable values.
 * Anything else (a parameter, a call, a spread, a member of anything else) is unknown, and the element keeps the walk.
 */
module.exports = function noAnimatedProver(t) {
  // Props the walk does not look at: React's own, and Loom's metadata (`loomBind`, `loomProps`, `loomCell`).
  const SKIPPED = new Set(['children', 'key', 'loomBind', 'loomProps', 'loomCell']);
  const PRIMITIVE_GLOBALS = new Set(['undefined', 'NaN', 'Infinity']);
  const PRIMITIVE_CALLS = new Set(['String', 'Number', 'Boolean', 'parseInt', 'parseFloat']);

  function unwrap(node) {
    while (
      t.isTSAsExpression(node) ||
      t.isTSNonNullExpression(node) ||
      t.isTSSatisfiesExpression(node) ||
      t.isTypeCastExpression(node) ||
      t.isParenthesizedExpression(node)
    ) {
      node = node.expression;
    }
    return node;
  }

  function importedFrom(scope, name, source) {
    const binding = scope.getBinding(name);
    if (binding === undefined || binding.kind !== 'module') {
      return null;
    }
    const spec = binding.path;
    if (!spec.isImportSpecifier() || spec.parent.source.value !== source) {
      return null;
    }
    return spec.node.imported.name || spec.node.imported.value;
  }

  function isReactHook(scope, callee, name) {
    callee = unwrap(callee);
    if (t.isIdentifier(callee)) {
      return importedFrom(scope, callee.name, 'react') === name;
    }
    return t.isMemberExpression(callee) && !callee.computed && t.isIdentifier(callee.property, {name}) && t.isIdentifier(callee.object, {name: 'React'});
  }

  function isStyleSheetCreate(scope, node) {
    node = unwrap(node);
    if (!t.isCallExpression(node) || node.arguments.length !== 1) {
      return false;
    }
    const callee = unwrap(node.callee);
    return (
      t.isMemberExpression(callee) &&
      !callee.computed &&
      t.isIdentifier(callee.property, {name: 'create'}) &&
      t.isIdentifier(callee.object) &&
      importedFrom(scope, callee.object.name, 'react-native') === 'StyleSheet'
    );
  }

  /** The const binding `name` refers to in `scope`, with its declarator, or null. */
  function constDeclarator(scope, name) {
    const binding = scope.getBinding(name);
    if (binding === undefined || !binding.constant || !binding.path.isVariableDeclarator() || !t.isIdentifier(binding.path.node.id)) {
      return null;
    }
    return binding;
  }

  /** Every reference to `binding` reads a member of it, and none writes, deletes or calls one. */
  function onlyMembersRead(binding) {
    for (const ref of binding.referencePaths) {
      const parent = ref.parentPath;
      if (!parent.isMemberExpression() || parent.node.object !== ref.node) {
        return false;
      }
      const outer = parent.parentPath;
      if (
        (outer.isAssignmentExpression() && outer.node.left === parent.node) ||
        outer.isUpdateExpression() ||
        (outer.isUnaryExpression() && outer.node.operator === 'delete') ||
        (outer.isCallExpression() && outer.node.callee === parent.node) ||
        (outer.isMemberExpression() && outer.node.object === parent.node)
      ) {
        return false;
      }
    }
    return true;
  }

  function propertyValues(object) {
    const values = new Map();
    for (const prop of object.properties) {
      if (!t.isObjectProperty(prop) || prop.computed) {
        return null;
      }
      const key = t.isIdentifier(prop.key) ? prop.key.name : t.isStringLiteral(prop.key) || t.isNumericLiteral(prop.key) ? String(prop.key.value) : null;
      if (key === null) {
        return null;
      }
      values.set(key, prop.value);
    }
    return values;
  }

  function isPrimitiveLiteral(node) {
    node = unwrap(node);
    return (
      t.isStringLiteral(node) ||
      t.isNumericLiteral(node) ||
      t.isBooleanLiteral(node) ||
      t.isNullLiteral(node) ||
      t.isBigIntLiteral(node) ||
      (t.isTemplateLiteral(node) && node.expressions.length === 0) ||
      (t.isUnaryExpression(node) && (node.operator === '-' || node.operator === '+') && t.isNumericLiteral(node.argument))
    );
  }

  function create() {
    const seen = new Map();

    /** The values `name.member` can take (a member of a const object), or null when unknown. */
    function memberValues(scope, member) {
      const object = unwrap(member.object);
      if (!t.isIdentifier(object)) {
        return null;
      }
      const binding = constDeclarator(scope, object.name);
      if (binding === null) {
        return null;
      }
      const init = unwrap(binding.path.node.init);
      let literal;
      let primitivesOnly;
      if (isStyleSheetCreate(binding.path.scope, init)) {
        literal = unwrap(init.arguments[0]);
        primitivesOnly = false; // React Native freezes the styles: a style is what its literal says
      } else if (t.isObjectExpression(init) && onlyMembersRead(binding)) {
        literal = init;
        primitivesOnly = true; // a plain object: only its primitive members are fixed
      } else {
        return null;
      }
      if (!t.isObjectExpression(literal)) {
        return null;
      }
      const values = propertyValues(literal);
      if (values === null) {
        return null;
      }
      if (primitivesOnly && ![...values.values()].every(isPrimitiveLiteral)) {
        return null;
      }
      if (!member.computed) {
        if (!t.isIdentifier(member.property)) {
          return null;
        }
        return {scope: binding.path.scope, nodes: values.has(member.property.name) ? [values.get(member.property.name)] : []};
      }
      const key = unwrap(member.property);
      if (t.isStringLiteral(key) || t.isNumericLiteral(key)) {
        const name = String(key.value);
        return {scope: binding.path.scope, nodes: values.has(name) ? [values.get(name)] : []};
      }
      // Any key: every member, and anything else is undefined or inherited from Object.prototype (functions).
      return {scope: binding.path.scope, nodes: [...values.values()]};
    }

    function proven(scope, node) {
      node = unwrap(node);
      if (node == null) {
        return true;
      }
      const cached = seen.get(node);
      if (cached !== undefined) {
        return cached;
      }
      seen.set(node, false); // a cycle proves nothing
      const result = decide(scope, node);
      seen.set(node, result);
      return result;
    }

    function decide(scope, node) {
      if (
        t.isStringLiteral(node) ||
        t.isNumericLiteral(node) ||
        t.isBooleanLiteral(node) ||
        t.isNullLiteral(node) ||
        t.isBigIntLiteral(node) ||
        t.isTemplateLiteral(node) ||
        t.isUnaryExpression(node) ||
        t.isBinaryExpression(node) ||
        t.isUpdateExpression(node) ||
        t.isFunction(node) ||
        t.isClassExpression(node) ||
        t.isJSXEmptyExpression(node)
      ) {
        return true;
      }
      if (t.isIdentifier(node)) {
        const binding = scope.getBinding(node.name);
        if (binding === undefined) {
          return PRIMITIVE_GLOBALS.has(node.name);
        }
        if (binding.path.isFunctionDeclaration() || binding.path.isClassDeclaration()) {
          return true;
        }
        const declared = constDeclarator(scope, node.name);
        return declared !== null && proven(declared.path.scope, declared.path.node.init);
      }
      if (t.isConditionalExpression(node)) {
        return proven(scope, node.consequent) && proven(scope, node.alternate);
      }
      if (t.isLogicalExpression(node)) {
        return node.operator === '&&' ? proven(scope, node.right) : proven(scope, node.left) && proven(scope, node.right);
      }
      if (t.isSequenceExpression(node)) {
        return proven(scope, node.expressions[node.expressions.length - 1]);
      }
      if (t.isAssignmentExpression(node)) {
        return node.operator !== '=' || proven(scope, node.right);
      }
      if (t.isArrayExpression(node)) {
        return node.elements.every(element => element === null || (!t.isSpreadElement(element) && proven(scope, element)));
      }
      if (t.isObjectExpression(node)) {
        return node.properties.every(prop => t.isObjectMethod(prop) || (t.isObjectProperty(prop) && proven(scope, prop.value)));
      }
      if (t.isMemberExpression(node) || t.isOptionalMemberExpression(node)) {
        const values = memberValues(scope, node);
        return values !== null && values.nodes.every(value => proven(values.scope, value));
      }
      if (t.isCallExpression(node)) {
        const callee = unwrap(node.callee);
        if (t.isIdentifier(callee) && scope.getBinding(callee.name) === undefined && PRIMITIVE_CALLS.has(callee.name)) {
          return true;
        }
        if (t.isMemberExpression(callee) && t.isIdentifier(callee.object, {name: 'Math'}) && scope.getBinding('Math') === undefined) {
          return true;
        }
        if (isReactHook(scope, callee, 'useCallback')) {
          return node.arguments.length > 0 && t.isFunction(unwrap(node.arguments[0]));
        }
        if (isReactHook(scope, callee, 'useMemo')) {
          const fn = unwrap(node.arguments[0]);
          return (t.isArrowFunctionExpression(fn) && !t.isBlockStatement(fn.body) && proven(scope, fn.body)) === true;
        }
        return false;
      }
      return false;
    }

    return proven;
  }

  /** Whether every prop of the element at `path` (a host element, no spread) is proven to hold no Animated node. */
  function provable(path) {
    const proven = create();
    for (const attr of path.node.openingElement.attributes) {
      if (!t.isJSXAttribute(attr) || !t.isJSXIdentifier(attr.name)) {
        return false;
      }
      if (SKIPPED.has(attr.name.name) || attr.value == null || t.isStringLiteral(attr.value)) {
        continue;
      }
      if (!t.isJSXExpressionContainer(attr.value) || !proven(path.scope, attr.value.expression)) {
        return false;
      }
    }
    return true;
  }

  return {provable};
};
