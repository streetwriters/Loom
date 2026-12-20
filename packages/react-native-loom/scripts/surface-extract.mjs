// Reads the React Native sources (Flow/TS-style specs and static view configs) and returns the host surface:
// components with their props, events and commands. Used by gen-surface.mjs and check-surface.mjs.
import fs from 'node:fs';
import path from 'node:path';
import {createRequire} from 'node:module';

const require = createRequire(import.meta.url);
const hermes = require('hermes-parser');

const parseCache = new Map();
function parse(file) {
  if (!parseCache.has(file)) {
    const ast = hermes.parse(fs.readFileSync(file, 'utf8'), {flow: 'all', babel: true, sourceType: 'module'});
    parseCache.set(file, ast.program ?? ast);
  }
  return parseCache.get(file);
}

function resolveImport(from, source) {
  if (!source.startsWith('.')) return null;
  const base = path.resolve(path.dirname(from), source);
  for (const candidate of [base + '.js', path.join(base, 'index.js'), base]) {
    if (fs.existsSync(candidate) && fs.statSync(candidate).isFile()) return candidate;
  }
  return null;
}

/** Local type aliases and where each imported name comes from. */
function scope(file) {
  const ast = parse(file);
  const aliases = new Map();
  const imports = new Map();
  for (const node of ast.body) {
    const decl = node.type === 'ExportNamedDeclaration' && node.declaration ? node.declaration : node;
    if (decl.type === 'TypeAlias' || decl.type === 'OpaqueType') {
      aliases.set(decl.id.name, decl.right ?? decl.impltype);
    } else if (node.type === 'ImportDeclaration') {
      for (const spec of node.specifiers) {
        if (spec.type === 'ImportDefaultSpecifier') imports.set(spec.local.name, {from: node.source.value, name: 'default'});
        if (spec.type === 'ImportSpecifier') {
          imports.set(spec.local.name, {from: node.source.value, name: spec.imported.name});
        }
      }
    }
  }
  return {aliases, imports};
}

const EVENT_KINDS = {DirectEventHandler: 'direct', BubblingEventHandler: 'bubbling'};

function keyName(key) {
  return key.type === 'Identifier' ? key.name : (key.type === 'Literal' || key.type === 'StringLiteral') ? String(key.value) : null;
}

/** Collects `{props, events}` of a type; spreads and intersections resolve through aliases and relative imports. */
function collect(file, type, out, seen = new Set()) {
  if (!type) return;
  switch (type.type) {
    case 'TypeOperator':
    case 'NullableTypeAnnotation':
      return collect(file, type.typeAnnotation, out, seen);
    case 'IntersectionTypeAnnotation':
    case 'UnionTypeAnnotation':
      for (const t of type.types) collect(file, t, out, seen);
      return;
    case 'GenericTypeAnnotation': {
      const name = type.id.name;
      if (!name) return;
      if ((name === 'Readonly' || name === '$ReadOnly' || name === '$ReadOnlyArray') && type.typeParameters) {
        return collect(file, type.typeParameters.params[0], out, seen);
      }
      const key = file + '#' + name;
      if (seen.has(key)) return;
      seen.add(key);
      const s = scope(file);
      if (s.aliases.has(name)) return collect(file, s.aliases.get(name), out, seen);
      const imp = s.imports.get(name);
      const target = imp && resolveImport(file, imp.from);
      if (target) return collect(target, {type: 'GenericTypeAnnotation', id: {name: imp.name}}, out, seen);
      return;
    }
    case 'ObjectTypeAnnotation':
      for (const prop of [...type.properties, ...(type.internalSlots ?? [])]) {
        if (prop.type === 'ObjectTypeSpreadProperty') {
          collect(file, prop.argument, out, seen);
        } else if (prop.type === 'ObjectTypeProperty') {
          const name = keyName(prop.key);
          if (name == null) continue;
          let value = prop.value;
          while (value && (value.type === 'NullableTypeAnnotation' || value.type === 'TypeOperator')) {
            value = value.typeAnnotation;
          }
          const generic = value && value.type === 'GenericTypeAnnotation' ? value.id.name : null;
          if (generic && EVENT_KINDS[generic]) out.events[name] = EVENT_KINDS[generic];
          else if (value && value.type === 'FunctionTypeAnnotation' && /^on[A-Z]/.test(name)) out.events[name] = out.events[name] ?? 'handler';
          else out.props.add(name);
        }
      }
      return;
    default:
  }
}

function objectKeys(node) {
  return node && node.type === 'ObjectExpression'
    ? node.properties.filter(p => p.type === 'Property' || p.type === 'ObjectProperty').map(p => keyName(p.key)).filter(Boolean)
    : [];
}

function findProperty(node, name) {
  return node.properties.find(p => (p.type === 'Property' || p.type === 'ObjectProperty') && keyName(p.key) === name)?.value;
}

function walk(node, visit) {
  if (!node || typeof node !== 'object') return;
  if (Array.isArray(node)) return node.forEach(n => walk(n, visit));
  if (typeof node.type === 'string') visit(node);
  for (const key of Object.keys(node)) {
    if (key === 'loc' || key === 'range' || key === 'parent') continue;
    walk(node[key], visit);
  }
}

/** Components a file declares, from `codegenNativeComponent<Props>('Name')` and static view configs. */
export function componentsOf(file) {
  const ast = parse(file);
  const found = [];
  walk(ast, node => {
    if (node.type === 'CallExpression' && node.callee.type === 'Identifier' && node.callee.name === 'codegenNativeComponent') {
      const nameArg = node.arguments[0];
      const optionsArg = node.arguments[1];
      const name = nameArg?.value;
      const paper = optionsArg ? findProperty(optionsArg, 'paperComponentName')?.value : null;
      const excluded = optionsArg ? (findProperty(optionsArg, 'excludedPlatforms')?.elements ?? []).map(e => e.value) : [];
      const out = {props: new Set(), events: {}};
      const typeArg = node.typeArguments?.params?.[0];
      collect(file, typeArg, out);
      found.push({name: paper ?? name, codegenName: name, props: out.props, events: out.events, excludedPlatforms: excluded, source: 'spec'});
    }
    if (node.type === 'ObjectExpression') {
      const cls = findProperty(node, 'uiViewClassName');
      if (cls && typeof cls.value === 'string') {
        const out = {props: new Set(objectKeys(findProperty(node, 'validAttributes') ?? {})), events: {}};
        for (const spread of node.properties.filter(p => p.type === 'SpreadElement' && p.argument.type === 'Identifier')) {
          const imp = scope(file).imports.get(spread.argument.name);
          const target = imp && resolveImport(file, imp.from);
          if (!target) continue;
          walk(parse(target), inner => {
            if (inner.type !== 'ObjectExpression') return;
            for (const k of objectKeys(findProperty(inner, 'validAttributes') ?? {})) out.props.add(k);
            for (const [field, kind] of [['directEventTypes', 'direct'], ['bubblingEventTypes', 'bubbling']]) {
              for (const k of objectKeys(findProperty(inner, field))) out.events[k] = kind;
            }
          });
        }
        for (const [field, kind] of [['directEventTypes', 'direct'], ['bubblingEventTypes', 'bubbling']]) {
          const types = findProperty(node, field);
          for (const k of objectKeys(types)) {
            const entry = types.properties.find(p => keyName(p.key) === k)?.value;
            const reg = entry && entry.type === 'ObjectExpression'
              ? (findProperty(entry, 'registrationName') ?? findProperty(findProperty(entry, 'phasedRegistrationNames') ?? {properties: []}, 'bubbled'))
              : null;
            out.events[reg?.value ?? k] = kind;
          }
        }
        found.push({name: cls.value, codegenName: cls.value, props: out.props, events: out.events, excludedPlatforms: [], source: 'config'});
      }
    }
    if (node.type === 'CallExpression' && node.callee.type === 'MemberExpression' && keyName(node.callee.property) === 'get'
      && node.callee.object.type === 'Identifier' && node.callee.object.name === 'NativeComponentRegistry') {
      const name = node.arguments[0]?.value;
      const out = {props: new Set(), events: {}};
      const typeArg = node.typeArguments?.params?.[0];
      collect(file, typeArg, out);
      walk(node.arguments[1], inner => {
        if (inner.type !== 'ObjectExpression') return;
        for (const k of objectKeys(findProperty(inner, 'validAttributes') ?? {})) out.props.add(k);
        const direct = findProperty(inner, 'directEventTypes');
        const bubbling = findProperty(inner, 'bubblingEventTypes');
        for (const k of objectKeys(direct)) out.events[k] = 'direct';
        for (const k of objectKeys(bubbling)) out.events[k] = 'bubbling';
      });
      found.push({name, codegenName: name, props: out.props, events: out.events, excludedPlatforms: [], source: 'config'});
    }
  });
  return found;
}

/** `supportedCommands` of every `codegenNativeCommands` call in a file. */
export function commandsOf(file) {
  const commands = [];
  walk(parse(file), node => {
    if (node.type === 'CallExpression' && node.callee.type === 'Identifier' && node.callee.name === 'codegenNativeCommands') {
      const list = findProperty(node.arguments[0], 'supportedCommands');
      for (const el of list?.elements ?? []) commands.push(el.value);
    }
  });
  return commands;
}

export function viewPropsOf(rn) {
  const file = path.join(rn, 'Libraries/Components/View/ViewPropTypes.js');
  const out = {props: new Set(), events: {}};
  collect(file, {type: 'GenericTypeAnnotation', id: {name: 'ViewProps'}}, out);
  return out;
}

/** Method names of a class or interface member list in a file (public, no leading underscore). */
export function methodsOf(file, containerName) {
  const names = [];
  walk(parse(file), node => {
    const isClass = (node.type === 'ClassDeclaration' || node.type === 'ClassExpression') && node.id?.name === containerName;
    const isInterface = node.type === 'InterfaceDeclaration' && node.id.name === containerName;
    if (isClass) {
      for (const member of node.body.body) {
        if (['MethodDefinition', 'PropertyDefinition', 'ClassMethod', 'ClassProperty'].includes(member.type) && member.key?.name && !member.key.name.startsWith('_') && member.key.type === 'Identifier'
          && !member.static && member.kind !== 'constructor' && member.kind !== 'set') {
          names.push(member.key.name);
        }
      }
    } else if (isInterface) {
      for (const prop of node.body.properties) {
        if (prop.type === 'ObjectTypeProperty' && prop.key?.name) names.push(prop.key.name);
      }
    }
  });
  return [...new Set(names)];
}

/** The merged host surface of a react-native tree: `{components: {name: {props, events, commands}}}` (all sets of names). */
export function extractSurface(rn) {
  const files = [];
  (function read(dir) {
    for (const e of fs.readdirSync(dir, {withFileTypes: true})) {
      const p = path.join(dir, e.name);
      if (e.isDirectory()) {
        if (e.name !== '__tests__' && e.name !== 'node_modules') read(p);
      } else if (/NativeComponent\.js$|NativeComponents\.js$/.test(e.name)) files.push(p);
    }
  })(rn);
  const components = {};
  for (const file of files) {
    const commands = commandsOf(file);
    for (const c of componentsOf(file)) {
      const entry = (components[c.name] ??= {props: new Set(), events: new Set(), commands: new Set()});
      c.props.forEach(p => entry.props.add(p));
      Object.keys(c.events).forEach(e => entry.events.add(e));
      commands.forEach(cmd => entry.commands.add(cmd));
    }
  }
  return {components, sections: sectionsOf(rn)};
}

/** Non-component contracts: the NativeDOM and FabricUIManager methods Loom's binding answers, the native Animated module, native State types. */
function sectionsOf(rn) {
  const specs = path.join(rn, 'src/private/specs_DEPRECATED/modules');
  const state = new Set();
  (function read(dir) {
    for (const e of fs.readdirSync(dir, {withFileTypes: true})) {
      const p = path.join(dir, e.name);
      if (e.isDirectory()) read(p);
      else if (/State\.h$/.test(e.name)) state.add(e.name.replace(/\.h$/, ''));
    }
  })(path.join(rn, 'ReactCommon/react/renderer/components'));
  const dom = path.join(rn, 'src/private/webapis/dom/nodes/specs/NativeDOM.js');
  return {
    nativeDOM: new Set([...methodsOf(dom, 'Spec'), ...methodsOf(dom, 'RefinedSpec')]),
    fabricUIManager: new Set(methodsOf(path.join(rn, 'Libraries/ReactNative/FabricUIManager.js'), 'Spec')),
    nativeAnimated: new Set(methodsOf(path.join(specs, 'NativeAnimatedModule.js'), 'Spec')),
    state,
  };
}
