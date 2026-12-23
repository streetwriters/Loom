'use strict';

/**
 * The `paint` feature: drawings are built when the app is built, not when it runs.
 *
 *  - A `paint(...)` (or `warp.xxx(...)`) that depends on nothing at runtime is run by the compiler, and the program
 *    it makes is shipped as data. At runtime there is no function to call, nothing to check and nothing to flatten.
 *  - A `paint(...)` that depends on the component (a prop, a hook result) is still a function, but each shape and
 *    gradient inside it that depends on nothing is built by the compiler and used as a constant: the function only
 *    builds what actually changes.
 *  - A `paint(...)` that depends only on things the compiler cannot evaluate (an import from another file, say) is
 *    built once on first use, not on every render.
 *
 * What counts as "depends on nothing": literals, the `w` and `h` of the build function, imports of Loom's own
 * drawing functions, `const`s at the top of the file (or in the build function) whose value is such an expression,
 * `Math`, and `clock`. Anything else (a prop, a hook, a call to another function, `Math.random`, `Date`, `this`)
 * is not, and that part stays code, so nothing a drawing can do is lost. A part the compiler fails to evaluate is
 * left as it was, and reports its error at run time as before.
 *
 * Needs the build's platform (colors are processed per platform); without it only the first-use caching applies.
 */
const nodePath = require('path');
const {runtime, evaluate} = require('./paintEval');
const {isWidgetFunction, isJestMockFactory} = require('react-native-loom/babel/flow');

const ITEMS = new Set(['bleed', 'above', 'group', 'rect', 'roundRect', 'circle', 'oval', 'line', 'arc', 'path', 'text', 'svg']);
const VALUES = new Set(['linear', 'radial', 'sweep', 'color', 'noise', 'clock', 'size', 'parsePathData']);
const PURE = new Set([...ITEMS, ...VALUES, 'paint', 'warp']);
// `noise` comes from Loom itself.
const PACKAGES = new Set(['@react-native-loom/paint', 'react-native-loom']);
const GLOBALS = new Set(['undefined', 'NaN', 'Infinity', 'Math']);
const IMPURE_MEMBERS = new Set(['random', 'now']);
// Data of this many characters of JSON or more is shipped as a string.
const LITERAL_LIMIT = 600;

function generatorOf() {
  try {
    const core = require.resolve('@babel/core');
    const file = require.resolve('@babel/generator', {paths: [nodePath.dirname(core), __dirname]});
    const mod = require(file);
    return mod.default || mod;
  } catch {
    return null;
  }
}

module.exports = function paintFeature(api, options) {
  const t = api.types;
  const platform = api.caller(caller => (caller ? caller.platform : undefined));
  const generator = generatorOf();
  const done = new WeakSet();
  const report = typeof options.paintReport === 'function' ? options.paintReport : null;
  function note(path, state, outcome, detail) {
    if (report !== null) {
      report({file: state.file.opts.filename, line: path.node.loc ? path.node.loc.start.line : 0, outcome, detail});
    }
  }

  // ---- reading the code ---------------------------------------------------------------------------------------

  /** The name `identifier` has in react-native-loom ('*' for the whole module), or null. */
  function loomName(scope, identifier) {
    const binding = scope.getBinding(identifier.name);
    if (binding === undefined || binding.kind !== 'module') {
      return null;
    }
    const specifier = binding.path;
    if (!specifier.parent || specifier.parent.source === undefined || !PACKAGES.has(specifier.parent.source.value)) {
      return null;
    }
    if (specifier.isImportSpecifier()) {
      return specifier.node.imported.name || specifier.node.imported.value;
    }
    return specifier.isImportNamespaceSpecifier() ? '*' : null;
  }

  function unwrap(node) {
    while (node && (t.isTSAsExpression(node) || t.isTSNonNullExpression(node) || t.isTSSatisfiesExpression(node) || t.isTypeCastExpression(node) || t.isTSTypeAssertion(node))) {
      node = node.expression;
    }
    return node;
  }

  function scrub(node) {
    if (Array.isArray(node)) {
      return node.map(scrub);
    }
    if (node === null || typeof node !== 'object' || typeof node.type !== 'string') {
      return node;
    }
    node = unwrap(node);
    for (const key of Object.keys(node)) {
      if (key === 'typeAnnotation' || key === 'returnType' || key === 'typeParameters' || key === 'typeArguments' || key === 'predicate') {
        node[key] = null;
      } else if (key !== 'loc' && key !== 'leadingComments' && key !== 'trailingComments' && key !== 'innerComments') {
        const value = node[key];
        if (Array.isArray(value)) {
          node[key] = value.map(scrub);
        } else if (value !== null && typeof value === 'object' && typeof value.type === 'string') {
          node[key] = scrub(value);
        }
      }
    }
    return node;
  }

  /** The JavaScript of `node`, without type annotations. */
  function code(node) {
    return generator === null ? null : generator(scrub(t.cloneNode(node, true)), {comments: false, compact: false}).code;
  }

  // ---- what depends on nothing --------------------------------------------------------------------------------

  const MUTATORS = new Set(['push', 'pop', 'shift', 'unshift', 'splice', 'sort', 'reverse', 'fill', 'copyWithin', 'set', 'add', 'delete', 'clear', 'assign']);

  /** The value of a constant is changed somewhere in the file (an element set, `push` and so on). */
  function mutated(binding) {
    return binding.referencePaths.some(ref => {
      const parent = ref.parentPath;
      if (parent.isMemberExpression({object: ref.node})) {
        const grand = parent.parentPath;
        if ((grand.isAssignmentExpression() && grand.node.left === parent.node) || grand.isUpdateExpression() || (grand.isUnaryExpression({operator: 'delete'}))) {
          return true;
        }
        const property = parent.node.property;
        return grand.isCallExpression({callee: parent.node}) && !parent.node.computed && t.isIdentifier(property) && MUTATORS.has(property.name);
      }
      return false;
    });
  }

  /**
   * Collects what a part of a drawing needs in order to be run alone: the Loom names it uses, the constants it
   * reads, and whether it reads the build function's size.
   */
  class Needs {
    constructor(build) {
      this.build = build;
      this.imports = {};
      this.deps = [];
      this.names = new Set();
      this.size = false;
      this.busy = new Set();
      this.reason = null;
    }

    identifier(p) {
      const name = p.node.name;
      const binding = p.scope.getBinding(name);
      if (binding === undefined) {
        return GLOBALS.has(name) || this.blocked(name);
      }
      if (binding.kind === 'module') {
        const imported = loomName(p.scope, p.node);
        if (imported === null || (imported !== '*' && !PURE.has(imported))) {
          return this.blocked(name);
        }
        this.imports[name] = imported;
        return true;
      }
      if (this.build !== null && binding.kind === 'param' && binding.scope === this.build.scope) {
        this.size = true;
        return true;
      }
      const program = binding.scope.path.isProgram();
      if (program && binding.constant && (binding.kind === 'hoisted' || binding.kind === 'const') && this.helper(binding, name)) {
        return true;
      }
      if (binding.kind === 'const' && binding.constant) {
        const declarator = binding.path;
        if (!declarator.isVariableDeclarator() || !t.isIdentifier(declarator.node.id) || declarator.node.init === null) {
          return this.blocked(name);
        }
        if (this.names.has(name)) {
          return true;
        }
        if (this.busy.has(name) || mutated(binding)) {
          return this.blocked(name);
        }
        this.busy.add(name);
        const ok = this.expression(declarator.get('init'));
        this.busy.delete(name);
        if (!ok) {
          return false;
        }
        const init = code(declarator.node.init);
        if (init === null) {
          return false;
        }
        this.names.add(name);
        this.deps.push(`const ${name} = ${init};`);
        return true;
      }
      return this.blocked(name);
    }

    blocked(what) {
      if (this.reason === null) {
        this.reason = what;
      }
      return false;
    }

    /**
     * A function at the top of the file that depends on nothing at run time (a helper that builds shapes) can be
     * run by the compiler: it is added to what the part needs.
     */
    helper(binding, name) {
      let fn = null;
      if (binding.kind === 'hoisted' && binding.path.isFunctionDeclaration()) {
        fn = binding.path;
      } else if (binding.path.isVariableDeclarator() && binding.path.node.init !== null && (t.isArrowFunctionExpression(binding.path.node.init) || t.isFunctionExpression(binding.path.node.init))) {
        fn = binding.path.get('init');
      }
      if (fn === null || fn.node.async || fn.node.generator) {
        return false;
      }
      if (this.names.has(name)) {
        return true;
      }
      if (this.busy.has(name)) {
        return true;
      }
      this.busy.add(name);
      const inner = scan(fn);
      this.busy.delete(name);
      if (!inner.hoistable || !inner.evaluable) {
        return false;
      }
      Object.assign(this.imports, inner.needs.imports);
      for (const line of inner.needs.deps) {
        if (!this.deps.includes(line)) {
          this.deps.push(line);
        }
      }
      for (const dep of inner.needs.names) {
        this.names.add(dep);
      }
      const source = code(binding.kind === 'hoisted' ? fn.node : binding.path.node.init);
      if (source === null) {
        return false;
      }
      this.names.add(name);
      this.deps.push(binding.kind === 'hoisted' ? source : `const ${name} = ${source};`);
      return true;
    }

    /** `p` is an expression that depends on nothing at run time. */
    expression(p) {
      const node = p.node;
      switch (node.type) {
        case 'NumericLiteral':
        case 'StringLiteral':
        case 'BooleanLiteral':
        case 'NullLiteral':
          return true;
        case 'Identifier':
          return this.identifier(p);
        case 'TemplateLiteral':
          return p.get('expressions').every(e => this.expression(e));
        case 'ArrayExpression':
          return p.get('elements').every(e => e.node === null || (e.isSpreadElement() ? this.expression(e.get('argument')) : this.expression(e)));
        case 'ObjectExpression':
          return p.get('properties').every(prop => {
            if (prop.isSpreadElement()) {
              return this.expression(prop.get('argument'));
            }
            return prop.isObjectProperty() && (!prop.node.computed || this.expression(prop.get('key'))) && this.expression(prop.get('value'));
          });
        case 'UnaryExpression':
          return node.operator !== 'delete' && this.expression(p.get('argument'));
        case 'BinaryExpression':
        case 'LogicalExpression':
          return this.expression(p.get('left')) && this.expression(p.get('right'));
        case 'ConditionalExpression':
          return this.expression(p.get('test')) && this.expression(p.get('consequent')) && this.expression(p.get('alternate'));
        case 'ParenthesizedExpression':
        case 'TSAsExpression':
        case 'TSNonNullExpression':
        case 'TSSatisfiesExpression':
        case 'TypeCastExpression':
        case 'TSTypeAssertion':
          return this.expression(p.get('expression'));
        case 'MemberExpression':
        case 'OptionalMemberExpression': {
          const property = node.property;
          if (!node.computed && t.isIdentifier(property) && IMPURE_MEMBERS.has(property.name)) {
            return false;
          }
          return this.expression(p.get('object')) && (!node.computed || this.expression(p.get('property')));
        }
        case 'CallExpression':
        case 'OptionalCallExpression': {
          const callee = p.get('callee');
          if (!callee.isIdentifier() && !callee.isMemberExpression()) {
            return false;
          }
          return this.expression(callee) && p.get('arguments').every(a => (a.isSpreadElement() ? this.expression(a.get('argument')) : this.expression(a)));
        }
        default:
          return this.blocked(node.type);
      }
    }

    /** The statements that set up what `body` needs, then return `body`. */
    program(returned) {
      const lines = [];
      if (this.size) {
        const param = this.build.node.params[0];
        const pattern = param === undefined ? null : code(param);
        if (pattern === null || !(t.isIdentifier(param) || t.isObjectPattern(param))) {
          return null;
        }
        lines.push(`const ${pattern} = __size;`);
      }
      lines.push(...this.deps);
      lines.push(`return ${returned};`);
      return lines.join('\n');
    }
  }

  /**
   * What the whole call reads that is not declared inside it: `{reads, evaluable, needs}`. `reads` is false when it
   * reads something of the component (or `this`, or a value that differs from run to run).
   */
  function scan(callPath) {
    const needs = new Needs(null);
    const result = {hoistable: true, evaluable: true, needs};
    callPath.traverse({
      ThisExpression(p) {
        result.hoistable = false;
        p.stop();
      },
      AwaitExpression(p) {
        result.hoistable = false;
        p.stop();
      },
      YieldExpression(p) {
        result.hoistable = false;
        p.stop();
      },
      MemberExpression(p) {
        const property = p.node.property;
        if (!p.node.computed && t.isIdentifier(property) && IMPURE_MEMBERS.has(property.name)) {
          result.hoistable = false;
          p.stop();
        }
      },
      Identifier(p) {
        if (!p.isReferencedIdentifier()) {
          return;
        }
        const name = p.node.name;
        if (name === 'arguments') {
          result.hoistable = false;
          p.stop();
          return;
        }
        const binding = p.scope.getBinding(name);
        if (binding === undefined) {
          if (name === 'Date' || !(name === 'Number' || name === 'String' || name === 'Boolean' || GLOBALS.has(name))) {
            result.hoistable = false;
            p.stop();
          }
          return;
        }
        if (binding.path.isDescendant(callPath)) {
          return;
        }
        if (!binding.scope.path.isProgram()) {
          // A `const` in a component whose value is built from constants only is the same on every render.
          if (!needs.identifier(p)) {
            result.hoistable = false;
            p.stop();
          }
          return;
        }
        const stable = binding.kind === 'module' || ((binding.kind === 'const' || binding.kind === 'hoisted') && binding.constant);
        if (!stable) {
          result.hoistable = false;
          p.stop();
          return;
        }
        if (!needs.identifier(p)) {
          result.evaluable = false;
        }
      },
    });
    if (result.evaluable && callPath.isCallExpression() && callPath.node.arguments.some(a => t.isFunction(a) && (a.async || a.generator))) {
      result.evaluable = false;
    }
    return result;
  }

  // ---- emitting -----------------------------------------------------------------------------------------------

  function programOf(path) {
    return path.findParent(p => p.isProgram());
  }

  function fileState(path, state) {
    if (state.loomPaint === undefined) {
      const program = programOf(path);
      const id = program.scope.generateUidIdentifier('loomPaint');
      program.unshiftContainer(
        'body',
        t.variableDeclaration('const', [
          t.variableDeclarator(id, t.callExpression(t.identifier('require'), [t.stringLiteral('@react-native-loom/paint/runtime')])),
        ]),
      );
      state.loomPaint = id;
    }
    return state.loomPaint;
  }

  function slotFor(path, init) {
    const program = programOf(path);
    const slot = program.scope.generateUidIdentifier('paint');
    const decl = t.variableDeclaration('let', [t.variableDeclarator(slot)]);
    const body = program.get('body');
    let at = 0;
    while (at < body.length && (body[at].isImportDeclaration() || isRequireOf(body[at]))) {
      at++;
    }
    if (at === 0) {
      program.unshiftContainer('body', decl);
    } else {
      body[at - 1].insertAfter(decl);
    }
    return t.logicalExpression('||', slot, t.parenthesizedExpression(t.assignmentExpression('=', t.cloneNode(slot), init)));
  }

  function isRequireOf(statement) {
    return (
      statement.isVariableDeclaration() &&
      statement.node.declarations.length === 1 &&
      t.isCallExpression(statement.node.declarations[0].init) &&
      t.isIdentifier(statement.node.declarations[0].init.callee, {name: 'require'})
    );
  }

  /** Replaces `path` with the data a part of a drawing came out as, built once on first use. */
  function replaceWithData(path, state, data, rt) {
    const loom = fileState(path, state);
    // A drawing of any size is parsed natively from a string: building the same object from bytecode is slower.
    const json = JSON.stringify(data);
    const literal = json.length >= LITERAL_LIMIT ? t.stringLiteral(json) : t.valueToNode(data);
    const brands = json.includes('"$b"');
    const init = t.callExpression(t.memberExpression(t.cloneNode(loom), t.identifier(brands ? 'paintConst' : 'paintProgram')), [literal, t.numericLiteral(rt.encoding)]);
    const topLevel = path.getFunctionParent() === null;
    const replacement = topLevel ? init : slotFor(path, init);
    done.add(path.node);
    path.replaceWith(replacement);
  }

  /** Step: the call is evaluated by the compiler. */
  function runCall(path, state, needs, rt) {
    const source = code(path.node);
    if (source === null) {
      return false;
    }
    const body = needs.program(source);
    if (body === null) {
      return false;
    }
    const data = evaluate(rt, needs.imports, false, body);
    if (data === undefined) {
      return false;
    }
    replaceWithData(path, state, data, rt);
    return true;
  }

  function hoist(path) {
    if (path.getFunctionParent() === null) {
      return;
    }
    done.add(path.node);
    path.replaceWith(slotFor(path, path.node));
  }

  // ---- the visitor --------------------------------------------------------------------------------------------

  function isPaintCall(path) {
    const callee = path.node.callee;
    return t.isIdentifier(callee) && loomName(path.scope, callee) === 'paint';
  }

  function warpEffect(path) {
    const callee = path.node.callee;
    return t.isMemberExpression(callee) && !callee.computed && t.isIdentifier(callee.object) && loomName(path.scope, callee.object) === 'warp';
  }

  function itemCall(path) {
    const callee = path.node.callee;
    if (t.isIdentifier(callee)) {
      const name = loomName(path.scope, callee);
      return name !== null && ITEMS.has(name);
    }
    if (t.isMemberExpression(callee) && !callee.computed && t.isIdentifier(callee.object) && t.isIdentifier(callee.property)) {
      return loomName(path.scope, callee.object) === '*' && ITEMS.has(callee.property.name);
    }
    return false;
  }

  /** Builds, ahead of time, each shape of a drawing's build function that depends on nothing. */
  function foldParts(buildPath, state, rt) {
    const count = {total: 0, folded: 0};
    buildPath.traverse({
      CallExpression(u) {
        if (done.has(u.node) || !itemCall(u)) {
          return;
        }
        count.total++;
        const needs = new Needs(buildPath);
        if (!needs.expression(u)) {
          note(u, state, 'shape-left', needs.reason === null ? undefined : `reads ${needs.reason}`);
          return;
        }
        const source = code(u.node);
        const body = source === null ? null : needs.program(source);
        if (body === null) {
          return;
        }
        const data = evaluate(rt, needs.imports, needs.size, body);
        if (data === undefined) {
          return;
        }
        replaceWithData(u, state, data, rt);
        count.folded++;
        u.skip();
      },
    });
    return count;
  }

  function visitCall(path, state) {
      if (done.has(path.node)) {
        return;
      }
      const rt = platform === undefined ? null : runtime(platform, state.file.opts.filename ? nodePath.dirname(state.file.opts.filename) : process.cwd());
      if (warpEffect(path)) {
        if (rt === null) {
          return;
        }
        const scanned = scan(path);
        if (scanned.hoistable && scanned.evaluable && runCall(path, state, scanned.needs, rt)) {
          note(path, state, 'built', 'warp');
        } else {
          note(path, state, 'left', 'warp');
        }
        return;
      }
      if (!isPaintCall(path)) {
        return;
      }
      const args = path.node.arguments;
      if (args.length === 0 || args.length > 2 || !(t.isArrowFunctionExpression(args[0]) || t.isFunctionExpression(args[0])) || args[0].async || args[0].generator) {
        return;
      }
      if (path.findParent(p => p.isCallExpression() && done.has(p.node)) !== null) {
        return;
      }
      const scanned = scan(path);
      if (scanned.hoistable) {
        if (rt !== null && scanned.evaluable && runCall(path, state, scanned.needs, rt)) {
          note(path, state, 'built');
          return;
        }
        const parts = rt === null ? null : foldParts(path.get('arguments.0'), state, rt);
        const top = path.getFunctionParent() === null;
        hoist(path);
        note(path, state, top ? 'left' : 'first-use', parts === null ? undefined : `${parts.folded}/${parts.total} shapes built`);
        return;
      }
      const parts = rt === null ? null : foldParts(path.get('arguments.0'), state, rt);
      note(path, state, 'parts', parts === null ? 'no platform' : `${parts.folded}/${parts.total} shapes built`);
  }

  return {
    // Before anything else changes the code (the preset turns `const` into `var`, for one), in a pass of its own.
    programEnter(path, state) {
      path.traverse({
        Function(fn) {
          if (isWidgetFunction(fn) || isJestMockFactory(fn)) {
            fn.skip();
          }
        },
        CallExpression(call) {
          visitCall(call, state);
        },
      });
    },
    programExit() {},
    jsxElement() {},
  };
};
