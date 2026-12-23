'use strict';

// `loom setup`: configures a bare React Native app for Loom. Each step finds one anchor in its file
// (a block, a statement, a closing tag) and edits only there, so custom files work as long as the
// anchor is present. A step whose anchor is missing changes nothing and prints the manual edit.
// Every step is idempotent: a second run reports "already set up".

const fs = require('fs');
const path = require('path');
const {spawnSync} = require('child_process');

const MARK = 'react-native-loom';
const DOCS = 'https://streetwriters.github.io/Loom/guide/start/getting-started';
const TREE = 'node_modules/.loom/react-native';

// ---- text helpers ---------------------------------------------------------------------------------

/** Index just past the bracket that closes the one at `open` (`{`, `(` or `[`), skipping strings and comments. */
function matchClose(text, open) {
  const pairs = {'{': '}', '(': ')', '[': ']'};
  const stack = [];
  for (let i = open; i < text.length; i++) {
    const c = text[i];
    if (c === '"' || c === "'" || c === '`') {
      const q = c;
      for (i++; i < text.length && text[i] !== q; i++) if (text[i] === '\\') i++;
      continue;
    }
    if (c === '/' && text[i + 1] === '/') {
      while (i < text.length && text[i] !== '\n') i++;
      continue;
    }
    if (c === '/' && text[i + 1] === '*') {
      const end = text.indexOf('*/', i + 2);
      i = end < 0 ? text.length : end + 1;
      continue;
    }
    if (pairs[c]) stack.push(pairs[c]);
    else if (c === '}' || c === ')' || c === ']') {
      if (stack.pop() !== c) return -1;
      if (stack.length === 0) return i + 1;
    }
  }
  return -1;
}

/** The `name {` block at line start: {start, open, end} (end is past the closing brace), or null. */
function findBlock(text, name) {
  const m = new RegExp(`^[ \\t]*${name}\\s*\\{`, 'm').exec(text);
  if (!m) return null;
  const open = m.index + m[0].length - 1;
  const end = matchClose(text, open);
  return end < 0 ? null : {start: m.index, open, end};
}

/** Index of the end of the JS statement that starts at `from`: the `;` or newline at bracket depth 0. */
function statementEnd(text, from) {
  for (let i = from; i < text.length; i++) {
    const c = text[i];
    if (c === '{' || c === '(' || c === '[') {
      const end = matchClose(text, i);
      if (end < 0) return -1;
      i = end - 1;
    } else if (c === ';' || c === '\n') {
      if (c === '\n' && /^\s*[.?:+\-*/&|]/.test(text.slice(i + 1, i + 40))) continue;
      return i;
    }
  }
  return text.length;
}

// ---- steps: each returns {status, detail?, manual?} -------------------------------------------------
// status: 'done' (changed), 'already' (nothing to do), 'skipped' (anchor missing: manual edit needed).

const done = detail => ({status: 'done', detail});
const already = () => ({status: 'already'});
const skipped = (detail, manual) => ({status: 'skipped', detail, manual});

function settingsGradle(text, kts) {
  if (text.includes(MARK)) return already();
  const line = kts
    ? `apply(from = file("../node_modules/${MARK}/integration/android/loom.settings.gradle")) // ${MARK}`
    : `apply from: file("../node_modules/${MARK}/integration/android/loom.settings.gradle") // ${MARK}`;
  // Gradle allows only pluginManagement {} and plugins {} before other statements; Loom's script has to run
  // before autolinking, so it goes right after them.
  let at = 0;
  for (const name of ['pluginManagement', 'plugins']) {
    const block = findBlock(text, name);
    if (block) at = Math.max(at, block.end);
  }
  const head = text.slice(0, at);
  const tail = text.slice(at).replace(/^[ \t]*\r?\n?/, '');
  return {...done(), contents: `${head}${at ? '\n' : ''}${line}\n${tail}`};
}

function appBuildGradle(text) {
  if (text.includes(TREE)) return already();
  const block = findBlock(text, 'react');
  const manual = `In android/app/build.gradle, inside react { }:\n  reactNativeDir = file("../../${TREE}")`;
  if (!block) return skipped('no react { } block', manual);
  const body = text.slice(block.open + 1, block.end - 1);
  const value = `reactNativeDir = file("../../${TREE}") // ${MARK}`;
  const active = /^([ \t]*)reactNativeDir\s*=.*$/m.exec(body);
  let newBody;
  if (active) newBody = body.replace(active[0], `${active[1]}${value}`);
  else {
    const indent = (/\n([ \t]+)\S/.exec(body) || [, '    '])[1];
    newBody = `\n${indent}${value}${body}`;
  }
  return {...done(), contents: text.slice(0, block.open + 1) + newBody + text.slice(block.end - 1)};
}

function podfile(text) {
  if (text.includes(MARK)) return already();
  const manual = [
    'In ios/Podfile, replace the line that requires react_native_pods with:',
    `  require File.join(File.dirname(\`node --print "require.resolve('${MARK}/package.json')"\`), 'integration/ios/loom_pods')`,
    "  require File.join(Loom.react_native_path(__dir__), 'scripts/react_native_pods')",
    'and pass :path => Loom.react_native_path(__dir__) to use_react_native!.',
  ].join('\n');
  // The top-level statement that loads react_native_pods (require, require_relative, or a helper such as
  // node_require(...)); it ends where its brackets close.
  let start = -1;
  let end = -1;
  for (const m of text.matchAll(/^[a-z_]\w*\b/gm)) {
    let i = m.index;
    let depth = 0;
    for (; i < text.length; i++) {
      const c = text[i];
      if (c === '(' || c === '[') depth++;
      else if (c === ')' || c === ']') depth--;
      else if (c === '\n' && depth <= 0) break;
    }
    if (text.slice(m.index, i).includes('react_native_pods')) {
      start = m.index;
      end = i;
      break;
    }
  }
  if (start < 0) return skipped('no top-level require of react_native_pods', manual);
  const header = [
    `# ${MARK}: React Native from Loom's tree (materialized on pod install)`,
    `require File.join(File.dirname(\`node --print "require.resolve('${MARK}/package.json')"\`), 'integration/ios/loom_pods')`,
    `require File.join(Loom.react_native_path(__dir__), 'scripts/react_native_pods')`,
  ].join('\n');
  let out = text.slice(0, start) + header + text.slice(end);
  // Every use_react_native! call: a second target (an app extension) on the stock tree pulls React Native's pods from
  // two sources.
  const calls = /use_react_native!\s*\(/g;
  let call;
  let found = false;
  while ((call = calls.exec(out))) {
    found = true;
    const callEnd = matchClose(out, call.index + call[0].length - 1);
    const args = out.slice(call.index, callEnd);
    const path_ = /:path\s*=>\s*[^,\n)]+/.exec(args);
    const newArgs = path_
      ? args.replace(path_[0], ':path => Loom.react_native_path(__dir__)')
      : args.replace(/\(\s*/, m => `${m}:path => Loom.react_native_path(__dir__),\n    `);
    out = out.slice(0, call.index) + newArgs + out.slice(callEnd);
    calls.lastIndex = call.index + newArgs.length;
  }
  if (!found) return skipped('no use_react_native!( call', manual);
  // react_native_post_install takes the same path as its second argument, defaulting to the stock tree.
  // Whatever the Podfile passes (config[:reactNativePath], a constant, a path expression) would be the stock tree.
  out = out.replace(/(react_native_post_install\(\s*installer)(?![\s,]*Loom\.react_native_path)(\s*,\s*|\s*(?=\)))((?:[^,()\n]|\([^()]*\))*)/g, (all, head, sep, arg) =>
    arg === '' || /^:|^\w+:(?!:)/.test(arg)
      ? `${head}, Loom.react_native_path(__dir__)${arg === '' ? '' : sep}${arg}`
      : `${head}${sep}Loom.react_native_path(__dir__)`,
  );
  return {...done(), contents: out};
}

function metroConfig(text, jsRenderer = 'loom', bundler = 'metro') {
  if (text.includes(MARK)) return already();
  const file = bundler === 'metro' ? 'metro.config.js' : 'rspack.config.js';
  const manual = `In ${file}, wrap the exported config:\n  const {withLoom} = require('${MARK}/integration/${bundler}');\n  module.exports = withLoom(<your config>, __dirname);`;
  const m = /^module\.exports\s*=\s*/m.exec(text) || /^export\s+default\s+/m.exec(text);
  if (!m) return skipped('no module.exports = or export default statement', manual);
  const esm = m[0].startsWith('export');
  const from = m.index + m[0].length;
  const end = statementEnd(text, from);
  if (end < 0) return skipped('could not find the end of module.exports', manual);
  const expr = text.slice(from, end).trim();
  if (!expr) return skipped('module.exports has no value', manual);
  const option = jsRenderer === 'fabric' ? ", {jsRenderer: 'fabric'}" : '';
  const out = esm
    ? `import {withLoom} from '${MARK}/integration/${bundler}${bundler === 'rspack' ? '.js' : ''}'; // ${MARK}\n${text.slice(0, m.index)}` +
      `export default withLoom(${expr}, import.meta.dirname${option});` +
      text.slice(end).replace(/^;/, '')
    : `${text.slice(0, m.index)}const {withLoom} = require('${MARK}/integration/${bundler}'); // ${MARK}\n` +
    `module.exports = withLoom(${expr}, __dirname${option});` +
    text.slice(end).replace(/^;/, '');
  return {...done(), contents: out};
}

/** What follows an inserted line that ends in a comment. */
const onNewLine = rest => (/^[ \t]*\r?\n/.test(rest) ? rest : `\n  ${rest.trimStart()}`);

function rnConfig(text) {
  const value = `require('react-native-loom/integration/reactNativePath')(__dirname)`;
  const deps = `require('react-native-loom/integration/spm').dependencies(__dirname)`;
  if (text == null) return {...done('created'), contents: `module.exports = {reactNativePath: ${value}, dependencies: ${deps}}; // ${MARK}\n`};
  const hasPath = text.includes('integration/reactNativePath');
  const hasDeps = text.includes('integration/spm');
  if (hasPath && hasDeps) return already();
  const manual = `In react-native.config.js, set reactNativePath: ${value} and dependencies: ${deps}`;
  // Swift Package Manager apps: libraries Loom builds differently reach autolinking through `dependencies`.
  if (hasPath) {
    if (/\bdependencies\s*:/.test(text)) return skipped('react-native.config.js already has dependencies', `Merge ${deps} into its dependencies.`);
    const own = /reactNativePath\s*:\s*require\('react-native-loom\/integration\/reactNativePath'\)\(__dirname\)/.exec(text);
    if (!own) return skipped('reactNativePath is not the Loom one', manual);
    return {...done(), contents: text.replace(own[0], `${own[0]}, dependencies: ${deps}`)};
  }
  const existing = /reactNativePath\s*:\s*[^,\n}]+/.exec(text);
  const entries = `reactNativePath: ${value}, dependencies: ${deps}`;
  if (existing && !/\bdependencies\s*:/.test(text)) return {...done(), contents: text.replace(existing[0], entries)};
  if (existing) return {...done(), contents: text.replace(existing[0], `reactNativePath: ${value}`)};
  // module.exports = {...}, or module.exports = config with `const config = {...}` above it.
  const named = /module\.exports\s*=\s*([A-Za-z_$][\w$]*)\s*;?/.exec(text);
  const m = named
    ? new RegExp(`(?:const|let|var)\\s+${named[1]}\\s*=\\s*\\{`).exec(text)
    : /module\.exports\s*=\s*\{/.exec(text);
  if (!m) return skipped('module.exports is not an object literal', manual);
  const at = m.index + m[0].length;
  const withDeps = /\bdependencies\s*:/.test(text) ? '' : `\n  dependencies: ${deps}, // ${MARK}`;
  return {...done(), contents: `${text.slice(0, at)}\n  reactNativePath: ${value}, // ${MARK}${withDeps}${onNewLine(text.slice(at))}`};
}

/** An Expo app's react-native.config.js: only the libraries Loom builds differently, as the config plugin sets the rest. */
function expoRnConfig(text) {
  const deps = `require('react-native-loom/integration/spm').dependencies(__dirname)`;
  if (text == null) return {...done('created'), contents: `module.exports = {dependencies: ${deps}}; // ${MARK}\n`};
  if (text.includes('integration/spm')) return already();
  const named = /module\.exports\s*=\s*([A-Za-z_$][\w$]*)\s*;?/.exec(text);
  const m = named
    ? new RegExp(`(?:const|let|var)\\s+${named[1]}\\s*=\\s*\\{`).exec(text)
    : /module\.exports\s*=\s*\{/.exec(text);
  if (!m || /\bdependencies\s*:/.test(text)) {
    return skipped('react-native.config.js has dependencies of its own, or no object literal', `Merge ${deps} into its dependencies.`);
  }
  const at = m.index + m[0].length;
  return {...done(), contents: `${text.slice(0, at)}\n  dependencies: ${deps}, // ${MARK}${onNewLine(text.slice(at))}`};
}

function babelConfig(text) {
  const plugin = `'${MARK}/babel'`;
  if (text.includes(`${MARK}/babel`)) return already();
  const manual = `In babel.config.js, add ${plugin} to plugins: [...]`;
  const plugins = /plugins\s*:\s*\[/.exec(text);
  if (plugins) {
    const at = plugins.index + plugins[0].length;
    return {...done(), contents: `${text.slice(0, at)}${plugin}, ${text.slice(at).replace(/^\s*(?=\])/, '')}`};
  }
  const presets = /^([ \t]*)presets\s*:/m.exec(text);
  if (!presets) {
    const inline = /\{\s*presets\s*:/.exec(text);
    if (!inline) return skipped('no presets: or plugins: key', manual);
    return {...done(), contents: `${text.slice(0, inline.index + 1)}plugins: [${plugin}], ${text.slice(inline.index + 1).trimStart()}`};
  }
  return {...done(), contents: `${text.slice(0, presets.index)}${presets[1]}plugins: [${plugin}],\n${text.slice(presets.index)}`};
}

const TYPES_CONFIG = './node_modules/.loom/tsconfig.json';

/** Makes the app's tsconfig extend the one `loom materialize` writes: Loom's props and style types. */
const PROPS_TYPES = 'react-native-loom/props';

/** The `types` the app's tsconfig resolves to now (from its `extends` chain), or null when none is set. */
function inheritedTypes(root, file) {
  try {
    const ts = require(require.resolve('typescript', {paths: [root]}));
    const read = ts.readConfigFile(path.join(root, file), ts.sys.readFile);
    const types = ts.parseJsonConfigFileContent(read.config, ts.sys, root).options.types;
    return Array.isArray(types) ? types : null;
  } catch {
    return null;
  }
}

/** TypeScript replaces `types` across `extends`, so Loom's entry would drop the base's (`jest`, ...): list both. */
function withTypes(text, types) {
  const list = JSON.stringify([...types, PROPS_TYPES]).replace(/","/g, '", "');
  const own = /("compilerOptions"\s*:\s*\{)/.exec(text);
  if (!own) return text.replace(/\{/, `{\n  "compilerOptions": {\n    "types": ${list}\n  },`);
  if (/"types"\s*:/.test(text)) return text;
  return text.replace(own[1], `${own[1]}\n    "types": ${list},`);
}

function tsconfig(text, root, file) {
  if (text.includes('.loom/tsconfig.json')) return already();
  const types = inheritedTypes(root, file);
  const result = tsconfigExtends(text);
  if (result.status !== 'done' || types === null || types.includes(PROPS_TYPES)) return result;
  return {...result, contents: withTypes(result.contents, types)};
}

function tsconfigExtends(text) {
  const manual = `In tsconfig.json, extend Loom's types:\n  "extends": ["<your current base>", "${TYPES_CONFIG}"]`;
  const array = /("extends"\s*:\s*\[)([^\]]*)\]/.exec(text);
  if (array) {
    const items = array[2].trimEnd();
    const joined = items.trim() === '' ? `"${TYPES_CONFIG}"` : `${items}, "${TYPES_CONFIG}"`;
    return {...done(), contents: text.replace(array[0], `${array[1]}${joined}]`)};
  }
  const single = /("extends"\s*:\s*)("[^"]*")/.exec(text);
  if (single) return {...done(), contents: text.replace(single[0], `${single[1]}[${single[2]}, "${TYPES_CONFIG}"]`)};
  const open = /^(?:\s*(?:\/\/[^\n]*\n|\/\*[\s\S]*?\*\/))*\s*\{/.exec(text);
  if (!open) return skipped('tsconfig.json does not start with an object', manual);
  const at = open[0].length;
  return {...done(), contents: `${text.slice(0, at)}\n  "extends": "${TYPES_CONFIG}",${text.slice(at)}`};
}

function gradleProperties(text, values) {
  let out = text || '';
  let changed = false;
  for (const [key, value] of Object.entries(values)) {
    const re = new RegExp(`^${key.replace('.', '\\.')}=.*$`, 'm');
    const line = `${key}=${value}`;
    if (re.test(out)) {
      if (!out.match(re)[0].endsWith(`=${value}`)) {
        out = out.replace(re, line);
        changed = true;
      }
    } else {
      out = `${out}${out && !out.endsWith('\n') ? '\n' : ''}${line}\n`;
      changed = true;
    }
  }
  return changed ? {...done(), contents: out} : already();
}

function podfileProperties(text, values) {
  let json = {};
  try {
    json = text ? JSON.parse(text) : {};
  } catch {
    return skipped('ios/Podfile.properties.json is not valid JSON', `Set ${JSON.stringify(values)} in ios/Podfile.properties.json`);
  }
  if (Object.entries(values).every(([k, v]) => json[k] === v)) return already();
  return {...done(), contents: JSON.stringify({...json, ...values}, null, 2) + '\n'};
}

function androidManifest(text, settings) {
  const entries = Object.entries(settings).map(([k, v]) => `<meta-data android:name="loom.${k}" android:value="${v ? 1 : 0}" />`);
  const manual = `In AndroidManifest.xml, inside <application>:\n  ${entries.join('\n  ')}`;
  const close = text.lastIndexOf('</application>');
  if (close < 0) return skipped('no <application> element', manual);
  let out = text;
  let changed = false;
  for (const [k, v] of Object.entries(settings)) {
    const re = new RegExp(`<meta-data\\s+android:name="loom\\.${k}"\\s+android:value="([^"]*)"\\s*/>`);
    const want = v ? '1' : '0';
    const found = re.exec(out);
    if (found) {
      if (found[1] !== want) {
        out = out.replace(found[0], `<meta-data android:name="loom.${k}" android:value="${want}" />`);
        changed = true;
      }
      continue;
    }
    const at = out.lastIndexOf('</application>');
    const indent = (/\n([ \t]*)<\/application>/.exec(out) || [, '    '])[1] + '  ';
    out = `${out.slice(0, at).replace(/[ \t]*$/, '')}${indent}<meta-data android:name="loom.${k}" android:value="${want}" />\n${out.slice(at).replace(/^/, indent.slice(2))}`;
    changed = true;
  }
  return changed ? {...done(), contents: out} : already();
}

function infoPlist(text, settings) {
  const entries = Object.entries(settings).map(([k, v]) => `\t\t<key>${k}</key>\n\t\t<${v}/>\n`).join('');
  const block = `\t<key>Loom</key>\n\t<dict>\n${entries}\t</dict>\n`;
  const manual = `In Info.plist, add:\n${block}`;
  if (/<key>Loom<\/key>/.test(text)) {
    let out = text;
    const m = /<key>Loom<\/key>\s*<dict>([\s\S]*?)<\/dict>/.exec(out);
    if (!m) return skipped('the Loom key is not a dictionary', manual);
    let body = m[1];
    for (const [k, v] of Object.entries(settings)) {
      const re = new RegExp(`<key>${k}</key>\\s*<(true|false)\\s*/>`);
      if (re.test(body)) body = body.replace(re, `<key>${k}</key>\n\t\t<${v}/>`);
      else body = `${body.replace(/\s*$/, '')}\n\t\t<key>${k}</key>\n\t\t<${v}/>\n\t`;
    }
    out = out.replace(m[1], body);
    return out === text ? already() : {...done(), contents: out};
  }
  const close = text.lastIndexOf('</dict>');
  if (close < 0 || !text.includes('</plist>')) return skipped('no top-level <dict>', manual);
  return {...done(), contents: text.slice(0, close) + block + text.slice(close)};
}

// ---- the app --------------------------------------------------------------------------------------

function read(file) {
  try {
    return fs.readFileSync(file, 'utf8');
  } catch {
    return null;
  }
}

function firstExisting(root, names) {
  for (const n of names) if (fs.existsSync(path.join(root, n))) return n;
  return null;
}

/** The INFOPLIST_FILE values of the application targets in an Xcode project's project.pbxproj text. */
function appInfoPlists(pbxproj) {
  const objects = new Map();
  for (const m of pbxproj.matchAll(/^\t\t([0-9A-F]{24}) \/\*[^*]*\*\/ = \{/gm)) {
    // Objects sit at two tabs; nested dictionaries are indented deeper.
    const end = pbxproj.indexOf('\n\t\t};', m.index);
    objects.set(m[1], pbxproj.slice(m.index, end < 0 ? pbxproj.length : end));
  }
  const plists = new Set();
  for (const body of objects.values()) {
    if (!/isa = PBXNativeTarget;/.test(body) || !/productType = "com\.apple\.product-type\.application";/.test(body)) continue;
    const list = objects.get((/buildConfigurationList = ([0-9A-F]{24})/.exec(body) || [])[1]) || '';
    const configs = /buildConfigurations = \(([^)]*)\)/.exec(list);
    for (const id of configs ? configs[1].match(/[0-9A-F]{24}/g) || [] : []) {
      const file = /\bINFOPLIST_FILE = ("(?:[^"\\]|\\.)*"|[^;\n]+);/.exec(objects.get(id) || '');
      if (file) plists.add(file[1].replace(/^"|"$/g, '').replace(/^\$\((?:SRCROOT|PROJECT_DIR)\)\//, ''));
    }
  }
  return [...plists];
}

/**
 * The app's Info.plist: the application target's INFOPLIST_FILE in ios/*.xcodeproj, else the one next to
 * AppDelegate, else the only one outside tests.
 */
function findInfoPlist(root) {
  const ios = path.join(root, 'ios');
  if (!fs.existsSync(ios)) return null;
  const fromProjects = new Set();
  for (const dir of fs.readdirSync(ios)) {
    const pbxproj = path.join(ios, dir, 'project.pbxproj');
    if (!dir.endsWith('.xcodeproj') || dir === 'Pods.xcodeproj' || !fs.existsSync(pbxproj)) continue;
    for (const plist of appInfoPlists(fs.readFileSync(pbxproj, 'utf8'))) {
      if (fs.existsSync(path.join(ios, plist))) fromProjects.add(path.join('ios', plist));
    }
  }
  if (fromProjects.size === 1) return [...fromProjects][0];
  const candidates = [];
  for (const dir of fs.readdirSync(ios)) {
    const plist = path.join(ios, dir, 'Info.plist');
    if (!fs.existsSync(plist) || /tests?$/i.test(dir)) continue;
    const files = fs.readdirSync(path.join(ios, dir));
    candidates.push({plist, app: files.some(f => /^AppDelegate\./.test(f))});
  }
  const app = candidates.filter(c => c.app);
  if (app.length === 1) return path.relative(root, app[0].plist);
  return candidates.length === 1 ? path.relative(root, candidates[0].plist) : null;
}

/** Checks that the installed react-native minor matches this Loom release. */
/**
 * Yarn Berry installs Plug'n'Play by default, which has no node_modules for native builds to read. Sets
 * `nodeLinker: node-modules` in the project's .yarnrc.yml; returns null when nothing is needed, else what was done.
 * Looks from the app up to its repository root (the first folder holding yarn.lock or .git), never at or above
 * the home folder.
 */
function linkerStep(root, dryRun, home = require('os').homedir()) {
  let rc = null;
  let pnp = false;
  const outside = dir => {
    const rel = path.relative(dir, home);
    return rel === '' || (!rel.startsWith('..') && !path.isAbsolute(rel));
  };
  for (let dir = root; !outside(dir); dir = path.dirname(dir)) {
    if (rc === null && fs.existsSync(path.join(dir, '.yarnrc.yml'))) rc = path.join(dir, '.yarnrc.yml');
    if (fs.existsSync(path.join(dir, '.pnp.cjs')) || fs.existsSync(path.join(dir, '.pnp.js'))) pnp = true;
    if (fs.existsSync(path.join(dir, 'yarn.lock')) || fs.existsSync(path.join(dir, '.git')) || path.dirname(dir) === dir) break;
  }
  if (rc === null && !pnp) return null;
  rc = rc || path.join(root, '.yarnrc.yml');
  const text = read(rc) || '';
  if (/^nodeLinker:\s*['"]?node-modules['"]?\s*$/m.test(text) && !pnp) return null;
  if (!dryRun) {
    const out = /^nodeLinker:.*$/m.test(text)
      ? text.replace(/^nodeLinker:.*$/m, 'nodeLinker: node-modules')
      : `${text}${text === '' || text.endsWith('\n') ? '' : '\n'}nodeLinker: node-modules\n`;
    fs.writeFileSync(rc, out);
  }
  return rc;
}

function versionStep(root) {
  const loom = require('../package.json').version;
  const minor = v => (/^(\d+)\.(\d+)/.exec(v) || []).slice(1, 3).join('.');
  let rn;
  try {
    rn = JSON.parse(fs.readFileSync(require.resolve('react-native/package.json', {paths: [root]}), 'utf8')).version;
  } catch {
    return {status: 'failed', detail: 'react-native is not installed', manual: 'Install your app dependencies first (npm install), then run setup again.'};
  }
  if (minor(rn) !== minor(loom)) {
    const upstream = require('../overrides.json').upstream;
    const supported = upstream.supported || [upstream.version];
    return {
      status: 'failed',
      detail: `react-native ${rn} is not supported by Loom ${loom}, which supports react-native ${supported.join(', ')}`,
      manual:
        `Upgrade react-native to ${supported[supported.length - 1]}, or install a Loom release made for react-native ${minor(rn)} ` +
        `if one is published (npm view ${MARK} versions).`,
    };
  }
  return {status: 'already', detail: `react-native ${rn}, Loom ${loom}`};
}

/** Every step, in order: [{name, file, docs, run(text) -> result}]. */
function plan(root, options) {
  const switches = {'loom.renderer': 'true', 'loom.js': options.js};
  const settings = {jsRenderer: options.jsRenderer === 'loom'};
  const settingsFile = firstExisting(root, ['android/settings.gradle', 'android/settings.gradle.kts']);
  const appGradle = firstExisting(root, ['android/app/build.gradle', 'android/app/build.gradle.kts']);
  const metro = firstExisting(root, ['metro.config.js', 'metro.config.cjs', 'metro.config.mjs']);
  const rspack = firstExisting(root, ['rspack.config.mjs', 'rspack.config.js', 'rspack.config.cjs', 'rspack.config.ts']);
  const babel = firstExisting(root, ['babel.config.js', 'babel.config.cjs']);
  const rnc = firstExisting(root, ['react-native.config.js', 'react-native.config.cjs']) || 'react-native.config.js';
  const manifest = 'android/app/src/main/AndroidManifest.xml';
  const plist = findInfoPlist(root);
  const hasAndroid = fs.existsSync(path.join(root, 'android'));
  const hasIos = fs.existsSync(path.join(root, 'ios'));
  const steps = [];
  const missing = (name, file, docs, manual) => steps.push({name, file, docs, run: () => skipped(`${file} not found`, manual)});
  if (hasAndroid) {
    if (settingsFile) steps.push({name: 'Android: settings.gradle', file: settingsFile, docs: '#install', run: t => settingsGradle(t, settingsFile.endsWith('.kts'))});
    else missing('Android: settings.gradle', 'android/settings.gradle', '#install', `apply from: file("../node_modules/${MARK}/integration/android/loom.settings.gradle")`);
    if (appGradle) steps.push({name: 'Android: app/build.gradle', file: appGradle, docs: '#install', run: appBuildGradle});
    else missing('Android: app/build.gradle', 'android/app/build.gradle', '#install', `react { reactNativeDir = file("../../${TREE}") }`);
    steps.push({name: 'Android: gradle.properties', file: 'android/gradle.properties', docs: '/reference/configuration', create: true, run: t => gradleProperties(t, switches)});
    steps.push({name: 'Android: JS renderer setting', file: manifest, docs: '/guide/rendering/setup', run: t => androidManifest(t, settings)});
  }
  if (hasIos) {
    // A Swift Package Manager app has no Pods: the build links Loom's core, and the switches live in Podfile.properties.json too.
    if (!require('./spm').isSpmApp(root)) steps.push({name: 'iOS: Podfile', file: 'ios/Podfile', docs: '#install', run: podfile});
    steps.push({name: 'iOS: Podfile.properties.json', file: 'ios/Podfile.properties.json', docs: '/reference/configuration', create: true, run: t => podfileProperties(t, switches)});
    if (plist) steps.push({name: 'iOS: JS renderer setting', file: plist, docs: '/guide/rendering/setup', run: t => infoPlist(t, settings)});
    else missing('iOS: JS renderer setting', 'ios/<App>/Info.plist', '/guide/rendering/setup', infoPlist('<plist><dict></dict></plist>', settings).contents);
  }
  if (rspack) steps.push({name: 'Rspack', file: rspack, docs: '/reference/rspack', run: t => metroConfig(t, options.jsRenderer, 'rspack')});
  if (metro) steps.push({name: 'Metro', file: metro, docs: '#install', run: t => metroConfig(t, options.jsRenderer)});
  else if (!rspack) missing('Metro', 'metro.config.js', '#install', `module.exports = withLoom(<your config>, __dirname);`);
  steps.push({name: 'React Native CLI', file: rnc, docs: '#install', create: true, run: rnConfig});
  const tsconfigFile = firstExisting(root, ['tsconfig.json']);
  if (tsconfigFile) steps.push({name: 'TypeScript', file: tsconfigFile, docs: '/reference/build-tools#prop-types', run: t => tsconfig(t, root, tsconfigFile)});
  // Rspack runs the plugin in its own loader; a second run through the app's Babel config would fold twice.
  if (rspack && !metro) return steps;
  if (babel) steps.push({name: 'Babel plugin', file: babel, docs: '/guide/state/compiler', run: babelConfig});
  else missing('Babel plugin', 'babel.config.js', '/guide/state/compiler', `plugins: ['${MARK}/babel']`);
  return steps;
}

function runStep(root, step, dryRun) {
  const file = path.join(root, step.file);
  const text = read(file);
  if (text == null && !step.create) return skipped(`${step.file} not found`);
  let result;
  try {
    result = step.run(text);
  } catch (e) {
    result = {status: 'failed', detail: e.message};
  }
  if (result.status === 'done' && !dryRun) fs.writeFileSync(file, result.contents);
  return result;
}

// ---- interaction ----------------------------------------------------------------------------------

async function ask(question, choices, fallback) {
  if (!process.stdin.isTTY) return fallback;
  const readline = require('readline/promises');
  const rl = readline.createInterface({input: process.stdin, output: process.stdout});
  try {
    for (;;) {
      const answer = (await rl.question(question)).trim().toLowerCase();
      if (answer === '') return fallback;
      const hit = choices.find(c => c.keys.includes(answer));
      if (hit) return hit.value;
    }
  } finally {
    rl.close();
  }
}

function link(docs) {
  return docs.startsWith('/') ? `https://streetwriters.github.io/Loom${docs}` : `${DOCS}${docs}`;
}

async function setup(args, log = console.log) {
  const root = path.resolve(args.root || process.cwd());
  const dryRun = !!args['dry-run'];
  if (!fs.existsSync(path.join(root, 'package.json'))) throw new Error(`no package.json in ${root}; run setup from the app's root`);
  if (fs.existsSync(path.join(root, 'app.json')) && /"expo"\s*:/.test(read(path.join(root, 'app.json')) || '') && !fs.existsSync(path.join(root, 'android')) && !fs.existsSync(path.join(root, 'ios'))) {
    throw new Error(`this is an Expo app: add the "${MARK}" config plugin and run npx expo prebuild instead (${DOCS}#install)`);
  }

  log(`Loom setup${dryRun ? ' (dry run: nothing is written)' : ''}\n`);
  const linker = linkerStep(root, dryRun);
  if (linker !== null) {
    log(
      `${dryRun ? '! Yarn: would set' : '✓ Yarn: set'} nodeLinker: node-modules in ${path.relative(root, linker) || linker}\n` +
        "    React Native's native builds read node_modules, which Yarn's Plug'n'Play does not create.\n" +
        '    Delete .pnp.cjs and .pnp.loader.mjs, run yarn install, then run setup again.\n' +
        `    ${DOCS}#yarn`,
    );
    return dryRun ? 0 : 1;
  }
  const version = versionStep(root);
  if (version.status === 'failed') {
    log(`✗ Versions: ${version.detail}\n    ${version.manual}\n    ${DOCS}#loom-and-react-native-versions`);
    return 1;
  }
  log(`✓ Versions: ${version.detail}`);

  let js = args.js;
  if (js !== 'main' && js !== 'background') {
    js = args.yes
      ? 'background'
      : await ask(
          '\nWhere should JavaScript run?\n  1) Its own thread (default): heavy JavaScript never blocks a frame\n  2) The main thread: a tap is handled and drawn in the same frame\n> ',
          [
            {keys: ['1', 'background', 'b'], value: 'background'},
            {keys: ['2', 'main', 'm'], value: 'main'},
          ],
          'background',
        );
  }
  const jsRenderer = args['js-renderer'] === 'fabric' ? 'fabric' : 'loom';
  log(`\nJavaScript thread: ${js}. JS renderer: ${jsRenderer}.\n`);

  const manual = [];
  for (const step of plan(root, {js, jsRenderer})) {
    const r = runStep(root, step, dryRun);
    const mark = {done: '✓', already: '✓', skipped: '!', failed: '✗'}[r.status];
    const note = r.status === 'already' ? 'already set up' : r.detail || (dryRun ? 'would change' : 'changed');
    log(`${mark} ${step.name} (${step.file}): ${note}`);
    if (r.status === 'skipped' || r.status === 'failed') manual.push({step, r});
  }

  if (!dryRun) {
    // The tree holds the style types and the tsconfig the app now extends; the first build would make it anyway.
    try {
      require('./materialize').materialize({projectRoot: root, log: () => {}});
      log(`✓ Loom tree (${TREE}): ready`);
    } catch (e) {
      manual.push({step: {name: 'Loom tree', docs: '#install'}, r: {detail: e.message.split('\n')[0], manual: 'npx loom materialize'}});
    }
  }

  if (require('./spm').isSpmApp(root) && process.platform === 'darwin' && !dryRun && !args['skip-pods']) {
    log('\nSwift Package Manager');
    try {
      await require('./spmSync').prepare(root, log);
    } catch (e) {
      manual.push({step: {name: 'iOS: Swift Package Manager', docs: '/docs/start/swift-package-manager'}, r: {detail: e.message, manual: 'npx react-native spm update'}});
    }
  } else if (fs.existsSync(path.join(root, 'ios', 'Podfile')) && process.platform === 'darwin' && !dryRun && !args['skip-pods'] && !require('./spm').isSpmApp(root)) {
    const run = args.yes ? true : await ask('\nRun pod install now? [Y/n] ', [{keys: ['y', 'yes'], value: true}, {keys: ['n', 'no'], value: false}], true);
    if (run) {
      const bundler = fs.existsSync(path.join(root, 'Gemfile'));
      const [cmd, cmdArgs] = bundler ? ['bundle', ['exec', 'pod', 'install']] : ['pod', ['install']];
      log(`\n$ ${cmd} ${cmdArgs.join(' ')}   (in ios/)`);
      const res = spawnSync(cmd, cmdArgs, {cwd: path.join(root, 'ios'), stdio: 'inherit'});
      if (res.status !== 0) manual.push({step: {name: 'iOS: pod install', docs: '#install'}, r: {detail: 'pod install failed', manual: `cd ios && ${cmd} ${cmdArgs.join(' ')}`}});
    }
  }

  if (manual.length) {
    log(`\n${manual.length} step(s) need a manual edit:\n`);
    for (const {step, r} of manual) {
      log(`! ${step.name}: ${r.detail}`);
      if (r.manual) log(r.manual.split('\n').map(l => `    ${l}`).join('\n'));
      log(`    Docs: ${link(step.docs)}\n`);
    }
  }
  log(manual.length ? 'Fix the steps above, then build the app.' : '\nDone. Build and run the app as usual.');
  return manual.length ? 2 : 0;
}

module.exports = {setup, versionStep, linkerStep, runStep, tsconfig, settingsGradle, appBuildGradle, podfile, metroConfig, rnConfig, expoRnConfig, babelConfig, gradleProperties, podfileProperties, androidManifest, infoPlist, plan};
