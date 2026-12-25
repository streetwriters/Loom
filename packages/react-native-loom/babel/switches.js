'use strict';

/**
 * Trees React can put in each other's place: the branches of a conditional, and the returns of one function. React keeps
 * the state of a component that is at the same position of both, under elements of the same types, but each folded tree
 * is a type of its own. The elements on the way to such a component are marked (`extra.loomUnfolded`, which copies of
 * the node keep) and stay elements; what is beside them folds as usual.
 */
const LISTS = new Set(['map', 'flatMap']);
// React Native components with no state to lose: only what is inside them counts.
const PLAIN = new Set(['View', 'Text', 'Pressable', 'Image', 'ActivityIndicator']);

module.exports = function switches(t) {
  const isElement = path => path.isJSXElement() || path.isJSXFragment();
  const source = path => path.toString();

  // The variables being read, so that a function that renders itself ends.
  const reading = new Set();

  /** What an expression can render: elements, and the expressions that cannot be read here. */
  function leaves(path, out = []) {
    const node = path.node;
    if (node == null || t.isLiteral(node) || t.isJSXEmptyExpression(node) || (t.isIdentifier(node) && node.name === 'undefined')) {
      return out;
    }
    if (
      path.isJSXExpressionContainer() || path.isParenthesizedExpression() || path.isTSAsExpression() ||
      path.isTSSatisfiesExpression() || path.isTSNonNullExpression() || path.isTypeCastExpression()
    ) {
      return leaves(path.get('expression'), out);
    }
    if (path.isConditionalExpression()) {
      leaves(path.get('consequent'), out);
      return leaves(path.get('alternate'), out);
    }
    if (path.isLogicalExpression()) {
      if (node.operator !== '&&') {
        leaves(path.get('left'), out);
      }
      return leaves(path.get('right'), out);
    }
    if (path.isFunction()) {
      return returned(path, out);
    }
    if (path.isCallExpression() && t.isMemberExpression(node.callee) && t.isIdentifier(node.callee.property) && LISTS.has(node.callee.property.name) && node.arguments.length !== 0) {
      return leaves(path.get('arguments.0'), out);
    }
    if (path.isIdentifier()) {
      const binding = path.scope.getBinding(node.name);
      if (binding !== undefined && binding.constant && binding.path.isVariableDeclarator() && t.isIdentifier(binding.path.node.id) && binding.path.node.init != null && !reading.has(binding)) {
        reading.add(binding);
        const held = leaves(binding.path.get('init'));
        reading.delete(binding);
        if (held.some(isElement)) {
          out.push(...held);
          return out;
        }
      }
    }
    out.push(path);
    return out;
  }

  function returned(fn, out = []) {
    const body = fn.get('body');
    if (!body.isBlockStatement()) {
      return leaves(body, out);
    }
    body.traverse({
      Function(inner) {
        inner.skip();
      },
      ReturnStatement(statement) {
        leaves(statement.get('argument'), out);
      },
    });
    return out;
  }

  /** Where React looks for a leaf among its siblings: its key, else its position. */
  function place(leaf, position) {
    if (leaf.isJSXElement()) {
      for (const attribute of leaf.get('openingElement.attributes')) {
        if (attribute.isJSXAttribute() && attribute.node.name.name === 'key') {
          return 'key ' + source(attribute.get('value'));
        }
      }
    }
    return position;
  }

  /** `[place, leaf]` of everything the element is given to render. */
  function contents(element, isPlain) {
    const found = [];
    const add = (path, position) => leaves(path).forEach(leaf => found.push([place(leaf, position), leaf]));
    let index = 0;
    for (const child of element.get('children')) {
      if (child.isJSXText()) {
        index += t.react.buildChildren({children: [child.node]}).length;
      } else if (!(child.isJSXExpressionContainer() && child.get('expression').isJSXEmptyExpression())) {
        if (isElement(child)) {
          found.push([place(child, index), child]);
        } else {
          add(child, index);
        }
        index++;
      }
    }
    if (!isPlain && element.isJSXElement()) {
      for (const attribute of element.get('openingElement.attributes')) {
        if (attribute.isJSXAttribute() && attribute.node.value != null && !attribute.get('value').isStringLiteral()) {
          add(attribute.get('value'), 'prop ' + source(attribute.get('name')));
        }
      }
    }
    return found;
  }

  function nativeName(element, name) {
    const binding = element.scope.getBinding(name);
    if (binding === undefined || !binding.path.isImportSpecifier() || binding.path.parent.source.value !== 'react-native') {
      return null;
    }
    return binding.path.node.imported.name || binding.path.node.imported.value;
  }

  function mark(node, name) {
    node.extra = {...node.extra, [name]: true};
  }

  function typeOf(element) {
    if (element.isJSXFragment()) {
      return {name: 'Fragment', plain: true, text: false};
    }
    const name = source(element.get('openingElement.name'));
    if (name === 'Fragment' || name === 'React.Fragment') {
      return {name: 'Fragment', plain: true, text: false};
    }
    const native = nativeName(element, name);
    return {name, plain: PLAIN.has(native), text: native === 'Text'};
  }

  // The pairs of elements known to keep a component, and those the current pass has met: a tree that renders itself
  // comes back to a pair it is still reading, which adds nothing in that pass.
  const kept = new WeakMap();
  let met = new WeakMap();
  let progress = false;
  let repeated = false;
  const has = (pairs, a, b) => pairs.has(a.node) && pairs.get(a.node).has(b.node);
  const add = (pairs, a, b) => {
    if (!pairs.has(a.node)) {
      pairs.set(a.node, new WeakSet());
    }
    pairs.get(a.node).add(b.node);
  };

  /** Whether React keeps a component when one leaf replaces the other; marks the elements around it. */
  function keeps(a, b, inText) {
    if (!isElement(a) || !isElement(b)) {
      if (inText || isElement(a) || isElement(b)) {
        return false; // an unread expression in a Text is its string
      }
      return a.isCallExpression() && b.isCallExpression() ? source(a.get('callee')) === source(b.get('callee')) : source(a) === source(b);
    }
    const type = typeOf(a);
    if (type.name !== typeOf(b).name) {
      return false;
    }
    if (has(kept, a, b)) {
      return true;
    }
    if (has(met, a, b)) {
      repeated = true;
      return false;
    }
    add(met, a, b);
    let keeping = !type.plain;
    const others = contents(b, type.plain);
    for (const [at, leaf] of contents(a, type.plain)) {
      for (const [otherAt, other] of others) {
        if (at === otherAt && keeps(leaf, other, type.text)) {
          keeping = true;
        }
      }
    }
    if (keeping) {
      add(kept, a, b);
      progress = true;
      if (a.node !== b.node) {
        mark(a.node, 'loomUnfolded');
        mark(b.node, 'loomUnfolded');
      }
    }
    return keeping;
  }

  function compare(alternatives) {
    do {
      met = new WeakMap();
      progress = repeated = false;
      for (let i = 0; i < alternatives.length; i++) {
        for (let j = i + 1; j < alternatives.length; j++) {
          if (place(alternatives[i], 0) === place(alternatives[j], 0)) {
            keeps(alternatives[i], alternatives[j], false);
          }
        }
      }
    } while (progress && repeated); // a pair met before it was known to keep a component
  }

  /** Whether a child of a Text is a variable that can hold an element. */
  function holdsElement(path) {
    if (leaves(path).some(isElement)) {
      return true;
    }
    const binding = path.isIdentifier() ? path.scope.getBinding(path.node.name) : undefined;
    return (
      binding !== undefined &&
      !binding.constant &&
      binding.path.isVariableDeclarator() &&
      [binding.path.get('init'), ...binding.constantViolations.filter(at => at.isAssignmentExpression()).map(at => at.get('right'))].some(value => leaves(value).some(isElement))
    );
  }

  return function markSwitches(program) {
    program.traverse({
      ConditionalExpression(path) {
        if (!path.parentPath.isConditionalExpression()) {
          compare(leaves(path).filter(isElement));
        }
      },
      LogicalExpression(path) {
        if (path.node.operator !== '&&') {
          compare(leaves(path).filter(isElement));
        }
      },
      Function(path) {
        compare(returned(path).filter(isElement));
      },
      JSXExpressionContainer(path) {
        if (path.listKey === 'children' && holdsElement(path.get('expression'))) {
          mark(path.node.expression, 'loomElements');
        }
      },
    });
  };
};
