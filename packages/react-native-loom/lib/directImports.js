'use strict';

/**
 * Direct imports: a value imported from a barrel module (`react-native`, whose index requires every component and API
 * in lazy getters) is required from the module behind it instead. Metro bundles what a module requires, getters
 * included, so a single `import {View} from 'react-native'` bundled all of React Native; rewritten, only what an app
 * and its libraries use is bundled.
 *
 * The map comes from the barrel's own getters, and only getters of the exact form `return require('x')` or
 * `return require('x').name` are mapped, so a rewritten read evaluates the same thing as the getter did, as lazily.
 * Anything else (a getter that warns, a namespace import, a dynamic use) keeps the barrel.
 *
 * Rewritten requests carry `MARKER`, so the resolver can tell them from a library's own deep imports.
 */
const fs = require('fs');
const path = require('path');

const MARKER = 'react-native-loom/direct/';
const GETTER = /get (\w+)\(\)\s*\{\s*return require\('(\.\/[^']+)'\)\s*(?:\.\s*(\w+))?\s*;\s*\},/g;

/** `{name: [subpath, member | null]}` for the barrel at `indexFile`; subpaths are relative to its folder, without `.js`. */
function readBarrel(indexFile) {
  const source = fs.readFileSync(indexFile, 'utf8');
  const map = {};
  for (const [, name, request, member] of source.matchAll(GETTER)) {
    const subpath = request.slice(2).replace(/\.js$/, '');
    map[name] = [subpath, member === undefined ? null : member];
  }
  return map;
}

/** Writes the map for React Native's index in `rnDir` next to it, and returns its path and a hash of it. */
function writeMap(rnDir, outDir) {
  const map = {'react-native': readBarrel(path.join(rnDir, 'index.js'))};
  const json = JSON.stringify(map);
  fs.mkdirSync(outDir, {recursive: true});
  const file = path.join(outDir, 'direct-imports.json');
  if (!fs.existsSync(file) || fs.readFileSync(file, 'utf8') !== json) {
    fs.writeFileSync(file, json);
  }
  return {file, map, hash: require('crypto').createHash('sha1').update(json).digest('hex')};
}

/**
 * The Babel pass, run on a module's finished CommonJS output (integration/babelTransformer.js). It rewrites
 * `var _rn = require('react-native')` read only as `_rn.Name`, `const {Name} = require('react-native')` and
 * `require('react-native').Name`.
 */
function plugin({types: t}, {map}) {
  const isBarrelRequire = node =>
    t.isCallExpression(node) &&
    t.isIdentifier(node.callee, {name: 'require'}) &&
    node.arguments.length === 1 &&
    t.isStringLiteral(node.arguments[0]) &&
    map[node.arguments[0].value] !== undefined;
  const target = (source, name) => (Object.prototype.hasOwnProperty.call(map[source], name) ? map[source][name] : null);
  const read = (source, [subpath, member]) => {
    const call = t.callExpression(t.identifier('require'), [t.stringLiteral(MARKER + source + '/' + subpath)]);
    return member === null ? call : t.memberExpression(call, t.identifier(member));
  };
  const staticName = member =>
    !member.computed && t.isIdentifier(member.property) ? member.property.name : t.isStringLiteral(member.property) ? member.property.value : null;

  return {
    visitor: {
      MemberExpression(p) {
        if (!isBarrelRequire(p.node.object)) {
          return;
        }
        const source = p.node.object.arguments[0].value;
        const found = target(source, staticName(p.node));
        if (found !== null && !isWritten(p)) {
          p.replaceWith(read(source, found));
        }
      },
      VariableDeclarator(p) {
        const {id, init} = p.node;
        if (!isBarrelRequire(init) || !t.isVariableDeclaration(p.parent)) {
          return;
        }
        const source = init.arguments[0].value;
        if (t.isIdentifier(id)) {
          const binding = p.scope.getBinding(id.name);
          if (binding == null || binding.constantViolations.length > 0) {
            return;
          }
          // Every use must be one the binding knows of: the declaration goes away.
          let uses = 0;
          p.scope.getProgramParent().path.traverse({
            ReferencedIdentifier(ref) {
              if (ref.node.name === id.name && ref.scope.getBinding(id.name) === binding) {
                uses++;
              }
            },
          });
          if (uses !== binding.referencePaths.length) {
            return;
          }
          const reads = [];
          for (const ref of binding.referencePaths) {
            const parent = ref.parentPath;
            if (!parent.isMemberExpression() || parent.node.object !== ref.node || isWritten(parent)) {
              return;
            }
            const found = target(source, staticName(parent.node));
            if (found === null) {
              return;
            }
            reads.push([parent, found]);
          }
          for (const [parent, found] of reads) {
            parent.replaceWith(read(source, found));
          }
          p.remove();
          return;
        }
        if (t.isObjectPattern(id)) {
          const parts = [];
          for (const prop of id.properties) {
            const name = t.isObjectProperty(prop) && !prop.computed ? (t.isIdentifier(prop.key) ? prop.key.name : t.isStringLiteral(prop.key) ? prop.key.value : null) : null;
            const found = name !== null ? target(source, name) : null;
            if (found === null || !t.isIdentifier(prop.value)) {
              return;
            }
            parts.push(t.variableDeclarator(t.identifier(prop.value.name), read(source, found)));
          }
          p.replaceWithMultiple(parts);
        }
      },
    },
  };
}

/**
 * The same rewrite for a module that still has `import` declarations (a bundler that keeps ES modules, as Rspack does):
 * `import {View, Text} from 'react-native'` becomes one import per export from the module behind it. A default or
 * namespace import, a type import and a name the map does not hold keep the barrel.
 */
function esmPlugin({types: t}, {map}) {
  const nameOf = node => (t.isIdentifier(node) ? node.name : t.isStringLiteral(node) ? node.value : null);
  return {
    visitor: {
      ImportDeclaration(p) {
        const {node} = p;
        const source = node.source.value;
        if (map[source] === undefined || node.importKind === 'type' || node.importKind === 'typeof') {
          return;
        }
        const moved = [];
        const kept = [];
        for (const specifier of node.specifiers) {
          const name = t.isImportSpecifier(specifier) && (specifier.importKind == null || specifier.importKind === 'value') ? nameOf(specifier.imported) : null;
          const found = name !== null && Object.prototype.hasOwnProperty.call(map[source], name) ? map[source][name] : null;
          if (found === null) {
            kept.push(specifier);
          } else {
            moved.push([specifier.local, found]);
          }
        }
        if (moved.length === 0) {
          return;
        }
        const imports = moved.map(([local, [subpath, member]]) =>
          t.importDeclaration(
            [
              member === null
                ? t.importNamespaceSpecifier(t.identifier(local.name))
                : member === 'default'
                  ? t.importDefaultSpecifier(t.identifier(local.name))
                  : t.importSpecifier(t.identifier(local.name), t.identifier(member)),
            ],
            t.stringLiteral(MARKER + source + '/' + subpath),
          ),
        );
        if (kept.length > 0) {
          node.specifiers = kept;
          p.insertAfter(imports);
        } else {
          p.replaceWithMultiple(imports);
        }
      },
    },
  };
}

function isWritten(member) {
  const parent = member.parentPath;
  return (
    (parent.isAssignmentExpression() && parent.node.left === member.node) ||
    (parent.isUpdateExpression()) ||
    (parent.isUnaryExpression({operator: 'delete'}))
  );
}

module.exports = {MARKER, readBarrel, writeMap, plugin, esmPlugin};
