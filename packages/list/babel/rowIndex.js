'use strict';
/**
 * The files a LoomList cell can render, for production bundles (listBind.js): every `<LoomList>` render prop in the
 * app (`renderItem`, section headers, `ListHeaderComponent`, ...), the app files they reach through imports, and the
 * packages those files import. listBind compiles a file outside the set as a plain component, without a cell's
 * bindings and second render. A cell the index cannot follow (a `renderItem` handed in from elsewhere) makes the set
 * everything, as without the index; a component the index misses still renders in a cell, in values mode.
 */
const fs = require('fs');
const nodePath = require('path');
const crypto = require('crypto');
const {listFiles} = require('react-native-loom/babel/flowIndex');

const INDEX_VERSION = 1;
const LIST_SOURCES = new Set(['react-native', 'react-native-loom']);
const EXTENSIONS = ['.tsx', '.ts', '.jsx', '.js', '.mjs', '.cjs'];
const PLATFORMS = ['', '.ios', '.android', '.native'];

let tools = null;
let appRoot = null;

function parse(file) {
  if (tools === null) {
    // The app's own Babel, as the compiler runs with it.
    const core = nodePath.dirname(require.resolve('@babel/core/package.json', {paths: [appRoot || __dirname, __dirname]}));
    const load = name => require(require.resolve(name, {paths: [core]}));
    tools = {parser: load('@babel/parser'), traverse: load('@babel/traverse').default};
  }
  let source;
  try {
    source = fs.readFileSync(file, 'utf8');
  } catch {
    return null;
  }
  const plugins = /\.tsx$/.test(file) ? ['typescript', 'jsx'] : /\.ts$/.test(file) ? ['typescript'] : ['jsx', 'flow'];
  try {
    return tools.parser.parse(source, {sourceType: 'module', plugins: [...plugins, 'decorators-legacy', 'classProperties'], errorRecovery: true});
  } catch {
    return null;
  }
}

function isFile(file) {
  try {
    return fs.statSync(file).isFile();
  } catch {
    return false;
  }
}

/** Every platform variant of an app import (Metro picks one per platform), or the package it names. */
function resolve(fromFile, request) {
  if (!request.startsWith('.') && !nodePath.isAbsolute(request)) {
    const name = request.startsWith('@') ? request.split('/').slice(0, 2).join('/') : request.split('/')[0];
    try {
      return {pkg: nodePath.dirname(require.resolve(`${name}/package.json`, {paths: [nodePath.dirname(fromFile)]}))};
    } catch {
      return {files: []};
    }
  }
  const base = nodePath.resolve(nodePath.dirname(fromFile), request);
  const files = [];
  if (isFile(base)) {
    files.push(base);
  }
  for (const stem of [base, nodePath.join(base, 'index')]) {
    for (const platform of PLATFORMS) {
      for (const ext of EXTENSIONS) {
        if (isFile(stem + platform + ext)) {
          files.push(stem + platform + ext);
        }
      }
    }
  }
  return {files};
}

/** A file's imports, and the LoomList cell roots it holds: the JSX component names its render props use. */
function scan(file) {
  const ast = parse(file);
  const out = {imports: new Map(), lists: [], dynamic: false};
  if (ast === null) {
    return out;
  }
  // `LoomList` by name too, whatever it came from (a re-export, an optional require).
  const listNames = new Set(['LoomList']);
  const importOf = new Map(); // local name -> source
  tools.traverse(ast, {
    ImportDeclaration(path) {
      const source = path.node.source.value;
      out.imports.set(source, true);
      for (const spec of path.node.specifiers) {
        importOf.set(spec.local.name, source);
        const imported = spec.imported ? spec.imported.name || spec.imported.value : 'default';
        if (LIST_SOURCES.has(source) && imported === 'LoomList') {
          listNames.add(spec.local.name);
        }
      }
    },
    'ExportNamedDeclaration|ExportAllDeclaration'(path) {
      if (path.node.source) {
        out.imports.set(path.node.source.value, true);
      }
    },
    VariableDeclarator(path) {
      // const LoomList = require('react-native-loom').LoomList, const {LoomList: List} = ...
      const {id, init} = path.node;
      if (init && init.type === 'MemberExpression' && !init.computed && init.property.name === 'LoomList' && id.type === 'Identifier') {
        listNames.add(id.name);
      }
      if (id.type === 'ObjectPattern') {
        for (const prop of id.properties) {
          if (prop.type === 'ObjectProperty' && prop.key.type === 'Identifier' && prop.key.name === 'LoomList' && prop.value.type === 'Identifier') {
            listNames.add(prop.value.name);
          }
        }
      }
    },
    CallExpression(path) {
      const {callee, arguments: args} = path.node;
      const isRequire = callee.type === 'Identifier' && callee.name === 'require';
      const isImport = callee.type === 'Import';
      if ((isRequire || isImport) && args.length === 1 && args[0].type === 'StringLiteral') {
        out.imports.set(args[0].value, true);
      }
    },
  });
  const componentsIn = (path, names) => {
    path.traverse({
      JSXOpeningElement(el) {
        const name = el.node.name;
        if (name.type === 'JSXIdentifier' && /^[A-Z]/.test(name.name)) {
          names.add(name.name);
        } else if (name.type === 'JSXMemberExpression') {
          let object = name.object;
          while (object.type === 'JSXMemberExpression') {
            object = object.object;
          }
          names.add(object.name);
        }
      },
    });
  };
  tools.traverse(ast, {
    JSXOpeningElement(el) {
      const name = el.node.name;
      if (name.type !== 'JSXIdentifier' || !listNames.has(name.name)) {
        return;
      }
      for (const attr of el.get('attributes')) {
        if (attr.isJSXSpreadAttribute()) {
          out.dynamic = 'spread'; // render props from a spread: not followed
          continue;
        }
        const key = attr.node.name.name;
        if (!/^render|Component$/.test(key) || !attr.node.value) {
          continue;
        }
        const value = attr.get('value');
        const names = new Set();
        // The components a render prop renders, through `?:`, `&&` and `||`; a reason when it cannot be followed.
        const follow = expr => {
          if (expr.isConditionalExpression()) {
            return follow(expr.get('consequent')) || follow(expr.get('alternate'));
          }
          if (expr.isLogicalExpression()) {
            return follow(expr.get('left')) || follow(expr.get('right'));
          }
          if (expr.isFunction() || expr.isJSXElement()) {
            componentsIn(expr, names);
            return null;
          }
          if (expr.isNullLiteral() || expr.isBooleanLiteral() || (expr.isIdentifier() && expr.node.name === 'undefined')) {
            return null;
          }
          if (expr.isIdentifier()) {
            const binding = expr.scope.getBinding(expr.node.name);
            if (binding === undefined || binding.kind === 'param') {
              return `${key}={${expr.node.name}} (a parameter or global)`;
            }
            names.add(expr.node.name);
            if (binding.kind !== 'module') {
              // A local function or component: the file is in the set, and the components it renders.
              componentsIn(binding.path, names);
            }
            return null;
          }
          return `${key}={${expr.type}}`;
        };
        const reason = follow(value.isJSXExpressionContainer() ? value.get('expression') : value);
        if (reason !== null) {
          out.dynamic = reason;
          continue;
        }
        out.lists.push([...names].map(local => ({local, source: importOf.get(local) || null})));
      }
    },
  });
  return out;
}

/** The set, or null for everything. */
function compute(root) {
  appRoot = root;
  const files = new Set();
  const packages = new Set();
  const queue = [];
  const scanned = new Map();
  const scanOf = file => {
    if (!scanned.has(file)) {
      scanned.set(file, scan(file));
    }
    return scanned.get(file);
  };
  const addFile = file => {
    const real = fs.realpathSync(file);
    if (!files.has(real)) {
      files.add(real);
      queue.push(real);
    }
  };
  const follow = (fromFile, source) => {
    const target = resolve(fromFile, source);
    if (target.pkg !== undefined) {
      packages.add(fs.realpathSync(target.pkg) + nodePath.sep);
    } else {
      target.files.forEach(addFile);
    }
  };
  let lists = 0;
  for (const file of listFiles(root)) {
    const info = scanOf(file);
    if (info.lists.length === 0 && !info.dynamic) {
      continue;
    }
    if (info.dynamic) {
      return null;
    }
    lists += info.lists.length;
    // The file with the list holds the inline render props: it is compiled, but its other imports are not followed.
    files.add(fs.realpathSync(file));
    for (const names of info.lists) {
      for (const {source} of names) {
        if (source !== null) {
          follow(file, source);
        }
      }
    }
  }
  while (queue.length > 0) {
    const file = queue.pop();
    for (const source of scanOf(file).imports.keys()) {
      follow(file, source);
    }
  }
  return {files: [...files].sort(), packages: [...packages].sort(), lists};
}

/** Builds the set for `root` and writes it next to the flow index: {file, hash, lists} or {file: null} for everything. */
function prepare(root) {
  const started = Date.now();
  const set = compute(root);
  const dir = nodePath.join(root, 'node_modules', '.cache', 'react-native-loom');
  fs.mkdirSync(dir, {recursive: true});
  const file = nodePath.join(dir, 'rows.json');
  const body = JSON.stringify({version: INDEX_VERSION, set});
  fs.writeFileSync(file, body);
  const hash = crypto.createHash('sha1').update(body).digest('hex').slice(0, 12);
  return {file: set === null ? null : file, hash, ms: Date.now() - started, set};
}

let loaded = undefined;

/** listBind's question: may `filename` be rendered in a cell? True without an index. */
function inCellScope(filename) {
  if (loaded === undefined) {
    const file = process.env.LOOM_ROWS_FILE;
    loaded = null;
    if (file) {
      try {
        const {set} = JSON.parse(fs.readFileSync(file, 'utf8'));
        loaded = set === null ? null : {files: new Set(set.files), packages: set.packages};
      } catch {}
    }
  }
  if (loaded === null || !filename) {
    return true;
  }
  let real = filename;
  try {
    real = fs.realpathSync(filename);
  } catch {}
  // React Native's own components (Pressable, Image, ...) are what cells are made of.
  if (/[/\\]node_modules[/\\](\.loom[/\\])?react-native[/\\]/.test(real)) {
    return true;
  }
  return loaded.files.has(real) || loaded.packages.some(pkg => real.startsWith(pkg));
}

module.exports = {prepare, inCellScope, compute, scan};
