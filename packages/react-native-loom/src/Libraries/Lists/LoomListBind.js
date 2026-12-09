/**
 * LoomList bindings: the runtime half of the compiler's list analysis (babel/listBind.js).
 *
 * A cell is a React component instance, rendered with one real item. The compiler records, per component, how its
 * props reach host views as small programs; at render the programs are resolved against where each prop came from
 * (its provenance, `loomProps`), so a host view of a cell knows how its props follow from the item: `item.title`,
 * `item.likes + ' likes'`, `liked ? 'red' : 'gray'`. Native evaluates those programs for whichever item it binds into
 * the cell (LoomListBind.h), so scrolling binds rows in C++ with no JS.
 *
 * Compiled code calls, with `lp` the provenance a component received in `props.loomProps`:
 *   hb(lp, entries, vals, sigs, root)          the bindings of one host element (its `loomBind` prop)
 *   lp(lp, entries, vals, sigs, Comp, root)    the provenance a child component receives (its `loomProps` prop)
 *   prog(lp, program, vals, sigs)              one program: a signal's initial value, a computed value
 *   mark(fn, bindable)                         a compiled function: which of its props it uses bindably
 * `vals` are the current JS values the programs refer to (`['v', k]`, and `['a', name, k]` when the prop has no
 * provenance), `sigs` the signals they read (`['g', k]`).
 *
 * Anything a program cannot express makes the cell's item type a values-mode type (`cell.fail`): its cells render
 * again with each item native assigns them, which is correct but runs JS while scrolling. The reason is logged once.
 *
 * @flow
 * @format
 */

'use strict';

const React = require('react');
const {isSignal, signal: makeSignal, computed: makeComputed} = require('../Renderer/loom/LoomSignals');

/** The cell a component renders in, for the item-scoped signals (LoomHooks.js). */
const ItemScope: React.Context<any> = React.createContext(null);

let listsUsed = false;

/** A LoomList rendered a cell: from here on a hook may be inside one, so it reads `ItemScope` (LoomHooks.js). */
function noteList(): void {
  listsUsed = true;
}

function listsActive(): boolean {
  return listsUsed;
}

const STATIC = 'l';

function isStatic(node: any): boolean {
  return node[0] === STATIC;
}

function lit(value: any): Array<any> {
  return [STATIC, value];
}

/** Where a binding resolution fails: the type goes to values mode with the message. */
class Unbindable extends Error {
  name: string = 'Unbindable';
}

function fail(message: string): empty {
  throw new Unbindable(message);
}

// ---- JavaScript evaluation, for constant folding: the same operators native has (LoomListBind.cpp).

const STRING_METHODS = new Set([
  'charAt', 'slice', 'substring', 'toUpperCase', 'toLowerCase', 'trim', 'trimStart', 'trimEnd', 'startsWith',
  'endsWith', 'includes', 'indexOf', 'padStart', 'padEnd', 'repeat', 'toString', 'valueOf',
]);
const NUMBER_METHODS = new Set(['toFixed', 'toString', 'valueOf']);

function callMethod(name: string, receiver: any, args: Array<any>): any {
  if (typeof receiver === 'string' && STRING_METHODS.has(name)) {
    return (receiver: any)[name](...args);
  }
  if (typeof receiver === 'number' && NUMBER_METHODS.has(name)) {
    return (receiver: any)[name](...args);
  }
  return undefined;
}

function evaluateOp(op: string, a: Array<any>): any {
  switch (op) {
    case '?':
      return a[0] ? a[1] : a[2];
    case '&&':
      return a[0] && a[1];
    case '||':
      return a[0] || a[1];
    case '??':
      return a[0] ?? a[1];
    case '!':
      return !a[0];
    case 'neg':
      return -a[0];
    case 'num':
      return Number(a[0]);
    case 'str':
      return String(a[0]);
    case '===':
      return a[0] === a[1];
    case '!==':
      return a[0] !== a[1];
    case '==':
      // eslint-disable-next-line eqeqeq
      return a[0] == a[1];
    case '!=':
      // eslint-disable-next-line eqeqeq
      return a[0] != a[1];
    case '<':
      return a[0] < a[1];
    case '>':
      return a[0] > a[1];
    case '<=':
      return a[0] <= a[1];
    case '>=':
      return a[0] >= a[1];
    case '+':
      return a[0] + a[1];
    case '-':
      return a[0] - a[1];
    case '*':
      return a[0] * a[1];
    case '/':
      return a[0] / a[1];
    case '%':
      return a[0] % a[1];
    case 'tpl': {
      let out = '';
      for (let i = 0; i < a.length; i++) {
        out += String(a[i]);
      }
      return out;
    }
    case 'cat': {
      let out = '';
      for (let i = 0; i < a.length; i++) {
        out += a[i] == null || typeof a[i] === 'boolean' ? '' : String(a[i]);
      }
      return out;
    }
    case 'arr':
      return a.slice();
    default:
      return fail('an unknown operator `' + op + '`');
  }
}

function getOf(object: any, key: any): any {
  if (object == null) {
    return undefined;
  }
  if (typeof object === 'string') {
    return key === 'length' ? object.length : undefined;
  }
  return object[key];
}

// ---- Resolution: a compiled program against the provenance of its component.

type Context = {lp: any, vals: Array<any>, sigs: Array<any>, cell: any, deps: Array<any>, pure: boolean};

/**
 * The program with every prop, runtime value and signal replaced: an item path (`['p', src, segments]`), an
 * item-scoped signal (`['s', id, init]`), or a literal. Constant parts are folded to literals.
 */
function resolve(node: any, context: Context): Array<any> {
  const op = node[0];
  switch (op) {
    case 'l':
      return node;
    case 'a': {
      const args = context.lp != null ? context.lp.args : null;
      const provenance = args != null ? args[node[1]] : undefined;
      if (provenance !== undefined) {
        return provenance;
      }
      context.deps.push(0, node[2], context.vals[node[2]]);
      return lit(context.vals[node[2]]);
    }
    case 'v':
      context.deps.push(0, node[1], context.vals[node[1]]);
      return lit(context.vals[node[1]]);
    case 'g': {
      const sig = context.sigs[node[1]];
      if (!isSignal(sig) || sig.loomItem === undefined) {
        context.deps.push(1, node[1], sig); // a plain value (an item signal's program is the same for every item)
      }
      return resolveSignal(sig);
    }
    case 'p':
    case 's':
    case 'gt':
    case 'fnr':
      return node; // already resolved (a provenance from a parent; `gt` a getter's value, `fnr` a call)
    case 'fn':
    case 'fnm': {
      // A function JS calls per item: constant arguments fold now; otherwise a call native gets as a field.
      context.pure = false; // an app function: its result is never reused (it may not be pure)
      const member = op === 'fnm';
      const target = context.vals[node[1]];
      const fn = member ? (target != null ? target[node[2]] : undefined) : target;
      const thisArg = member ? target : undefined;
      if (typeof fn !== 'function') {
        return fail('a call of something that is not a function (`' + (member ? node[2] : 'a value') + '`)');
      }
      const first = member ? 4 : 3;
      const args = [];
      let constant = true;
      for (let i = first; i < node.length; i++) {
        const arg = resolve(node[i], context);
        constant = constant && isStatic(arg);
        args.push(arg);
      }
      if (constant) {
        return lit(fn.apply(thisArg, args.map(arg => arg[1])));
      }
      return ['fnr', fn, thisArg, node[member ? 3 : 2]].concat(args);
    }
    case 'js': {
      // A value JS processes per item (an image source): a literal now, a path as a processed field.
      const inner = resolve(node[2], context);
      if (isStatic(inner)) {
        return lit(processorOf(node[1])(inner[1]));
      }
      if (inner[0] !== 'p') {
        return fail('a computed value is passed where JS processes it per item (`' + node[1] + '`)');
      }
      return ['js', node[1], inner];
    }
    case 'get': {
      const object = resolve(node[1], context);
      const key = node[2];
      if (isStatic(object)) {
        return lit(getOf(object[1], key));
      }
      if (object[0] === 'p' && key !== 'length') {
        return ['p', object[1], object[2].concat([String(key)])];
      }
      return ['get', object, key];
    }
    case 'call': {
      const receiver = resolve(node[2], context);
      const args = [];
      let constant = isStatic(receiver);
      for (let i = 3; i < node.length; i++) {
        const arg = resolve(node[i], context);
        constant = constant && isStatic(arg);
        args.push(arg);
      }
      if (constant) {
        return lit(callMethod(node[1], receiver[1], args.map(arg => arg[1])));
      }
      return ['call', node[1], receiver].concat(args);
    }
    case 'obj': {
      const out = ['obj'];
      let constant = true;
      for (let i = 1; i < node.length; i += 2) {
        const value = resolve(node[i + 1], context);
        constant = constant && isStatic(value);
        out.push(node[i], value);
      }
      if (constant) {
        const object: {[string]: any} = {};
        for (let i = 1; i < out.length; i += 2) {
          object[out[i]] = out[i + 1][1];
        }
        return lit(object);
      }
      return out;
    }
    default: {
      const out = [op];
      let constant = true;
      for (let i = 1; i < node.length; i++) {
        const value = resolve(node[i], context);
        constant = constant && isStatic(value);
        out.push(value);
      }
      if (constant) {
        return lit(evaluateOp(op, out.slice(1).map(value => value[1])));
      }
      // Short-circuits with a constant left side resolve to one of their sides.
      if (op === '?' && isStatic(out[1])) {
        return out[1][1] ? out[2] : out[3];
      }
      if (op === '&&' && isStatic(out[1])) {
        return out[1][1] ? out[2] : out[1];
      }
      if (op === '||' && isStatic(out[1])) {
        return out[1][1] ? out[1] : out[2];
      }
      if (op === '??' && isStatic(out[1])) {
        return out[1][1] != null ? out[1] : out[2];
      }
      return out;
    }
  }
}

function resolveSignal(sig: any): Array<any> {
  if (!isSignal(sig)) {
    return lit(sig); // not a signal at runtime: a plain value
  }
  const item = sig.loomItem;
  if (item !== undefined) {
    return item.program;
  }
  return fail('a signal created outside the cell (module-level, or passed in) is combined with item values');
}

function cellOf(lp: any, sigs: ?Array<any>): any {
  if (lp != null) {
    return lp.cell;
  }
  if (sigs != null) {
    for (let i = 0; i < sigs.length; i++) {
      const sig = sigs[i];
      if (isSignal(sig) && sig.loomItem !== undefined) {
        return sig.loomItem.cell;
      }
    }
  }
  return undefined;
}

/** What `Comp` says about its props: a compiled component's map, 'host' for a native component, or null. */
function bindableOf(Comp: any): any {
  if (typeof Comp === 'string') {
    return 'host';
  }
  if (Comp == null || (typeof Comp !== 'function' && typeof Comp !== 'object')) {
    return null;
  }
  if (Comp.loomBindable != null) {
    return Comp.loomBindable;
  }
  const adapted = adapterOf(Comp);
  if (adapted != null) {
    return adapted;
  }
  if (typeof Comp === 'object') {
    // memo(Component), forwardRef(render)
    return bindableOf(Comp.type) ?? bindableOf(Comp.render);
  }
  return null;
}

function nameOf(Comp: any): string {
  if (typeof Comp === 'string') {
    return Comp;
  }
  if (Comp == null) {
    return 'a component';
  }
  return Comp.displayName || Comp.name || (Comp.type != null ? nameOf(Comp.type) : Comp.render != null ? nameOf(Comp.render) : 'a component');
}

function showEntry(show: any): Array<any> {
  return ['?', show, lit('flex'), lit('none')];
}

/** `{...rest}`: the props the parent gave that the function does not declare, each with its provenance. */
function restEntries(parent: any, declared: Array<string>, out: Array<any>): void {
  const args = parent != null ? parent.args : null;
  if (args == null) {
    return;
  }
  for (const name in args) {
    if (!declared.includes(name)) {
      out.push([name, args[name]]);
    }
  }
}

/** The bindings of one host element. */
function hb(parent: any, entries: Array<any>, vals: Array<any>, sigs: ?Array<any>, root: ?number): any {
  const cell = cellOf(parent, sigs);
  if (cell == null || cell.values) {
    return undefined;
  }
  return reuse(parent, cell, entries, root, undefined, vals, sigs, hbResolve);
}

function hbResolve(context: Context, entries: Array<any>, root: any): any {
  const {lp: parent, cell} = context;
  const out = [];
  try {
    for (let i = 0; i < entries.length; i++) {
      const entry = entries[i];
      if (entry[0] === '...') {
        restEntries(parent, entry[1], out);
        continue;
      }
      const resolved = resolve(entry[1], context);
      if (!isStatic(resolved)) {
        out.push([entry[0], resolved]);
      }
    }
  } catch (error) {
    if (error instanceof Unbindable) {
      cell.fail(error.message);
      return FAILED;
    }
    throw error;
  }
  if (root === 1 && parent != null && parent.show !== undefined) {
    out.push(['style.display', showEntry(parent.show)]);
  }
  return out.length === 0 ? undefined : {cell, entries: out};
}

/**
 * A call site's resolution, reused while what it read is the same: the parent's provenance (the object it is kept on),
 * the `vals` and plain `sigs` slots it read (each compared with `===`). Every cell renders the same call sites again
 * for each item (a catch-up), and resolving them is most of what a cell's render costs in JS. A resolution that called
 * an app function is never reused.
 */
const FAILED = {};

function reuse(parent: any, cell: any, site: any, extra: any, arg: any, vals: Array<any>, sigs: ?Array<any>, compute: (Context, any, any, any) => any): any {
  const holder = parent != null ? parent : cell;
  let sites = holder.loomResolved;
  if (sites === undefined) {
    sites = holder.loomResolved = new Map();
  }
  const record = sites.get(site);
  if (record !== undefined && record.extra === extra && depsHold(record.deps, vals, sigs || EMPTY)) {
    return record.result;
  }
  const context = {lp: parent, vals, sigs: sigs || EMPTY, cell, deps: [], pure: true};
  const result = compute(context, site, extra, arg);
  if (result === FAILED) {
    return undefined;
  }
  if (context.pure) {
    sites.set(site, {extra, deps: context.deps, result});
  }
  return result;
}

/** `deps` is flat `[source, index, value]` triples: source 0 is `vals`, 1 is `sigs`. */
function depsHold(deps: Array<any>, vals: Array<any>, sigs: Array<any>): boolean {
  for (let i = 0; i < deps.length; i += 3) {
    if ((deps[i] === 0 ? vals : sigs)[deps[i + 1]] !== deps[i + 2]) {
      return false;
    }
  }
  return true;
}

/** The provenance a child component receives. */
function lp(parent: any, entries: Array<any>, vals: Array<any>, sigs: ?Array<any>, Comp: any, root: ?number): any {
  const cell = cellOf(parent, sigs);
  if (cell == null || cell.values) {
    return undefined;
  }
  return reuse(parent, cell, entries, Comp, root, vals, sigs, lpResolve);
}

function lpResolve(context: Context, entries: Array<any>, Comp: any, root: any): any {
  const {lp: parent, cell} = context;
  const args: {[string]: any} = {};
  let any = false;
  let show = root === 1 && parent != null ? parent.show : undefined;
  try {
    for (let i = 0; i < entries.length; i++) {
      const entry = entries[i];
      if (entry[0] === '...') {
        const rest = [];
        restEntries(parent, entry[1], rest);
        for (let r = 0; r < rest.length; r++) {
          args[rest[r][0]] = rest[r][1];
          any = true;
        }
        continue;
      }
      const resolved = resolve(entry[1], context);
      if (isStatic(resolved)) {
        continue;
      }
      if (entry[0] === '__show') {
        show = show !== undefined ? ['&&', show, resolved] : resolved;
        continue;
      }
      args[entry[0]] = resolved;
      any = true;
    }
  } catch (error) {
    if (error instanceof Unbindable) {
      cell.fail(error.message);
      return FAILED;
    }
    throw error;
  }
  if (!any && show === undefined) {
    return undefined;
  }
  const bindable = bindableOf(Comp);
  if (bindable === 'host') {
    return {cell, args, show, host: true};
  }
  if (bindable == null) {
    cell.fail('`' + nameOf(Comp) + '` gets item data but is not compiled for LoomList (a library or class component)');
    return FAILED;
  }
  for (const name in args) {
    const verdict = bindable[name];
    if (verdict === true) {
      continue;
    }
    if (typeof verdict === 'string') {
      cell.fail('`' + nameOf(Comp) + '`: ' + verdict);
      return FAILED;
    }
    if (bindable['*'] !== undefined) {
      cell.fail('`' + nameOf(Comp) + '`: ' + bindable['*']);
      return FAILED;
    }
  }
  if (show !== undefined && bindable.__root !== true) {
    cell.fail('`' + nameOf(Comp) + '` is shown for some items only and has no root view to hide');
    return FAILED;
  }
  if (bindable.__adapter !== undefined) {
    // A library component: its native view turns the provenance into bindings, seeing its final props (LoomListHost).
    return {cell, args, show, adapter: bindable.__adapter};
  }
  return {cell, args, show};
}

/** One program, resolved: undefined when it is constant (or not in a cell). */
function prog(parent: any, program: any, vals: Array<any>, sigs: ?Array<any>): any {
  const cell = cellOf(parent, sigs);
  if (cell == null || cell.values) {
    return undefined;
  }
  return reuse(parent, cell, program, undefined, undefined, vals, sigs, progResolve);
}

function progResolve(context: Context, program: any): any {
  try {
    return resolve(program, context);
  } catch (error) {
    if (error instanceof Unbindable) {
      context.cell.fail(error.message);
      return FAILED;
    }
    throw error;
  }
}

/** A Text's children merged into its one string child (what React would show for them). */
function text(parts: Array<any>): string {
  let out = '';
  for (let i = 0; i < parts.length; i++) {
    const part = parts[i];
    out += part == null || typeof part === 'boolean' ? '' : String(part);
  }
  return out;
}

/** Whether a program follows the item in this cell (a conditional whose branches all render, each with its visibility). */
function dyn(parent: any, program: any, vals: Array<any>, sigs: ?Array<any>): boolean {
  const resolved = prog(parent, program, vals, sigs);
  return resolved !== undefined && !isStatic(resolved);
}

/**
 * A row function's root choice (`item.kind === 'a' ? <A/> : <B/>`): the cell renders one root, so the conditions are
 * registered with it and checked for every item of its type (LoomListController `rootChoice`).
 */
function choice(parent: any, program: any, vals: Array<any>, sigs: ?Array<any>, label: string): boolean {
  const cell = cellOf(parent, sigs);
  if (cell == null || cell.values) {
    return false;
  }
  let resolved;
  try {
    resolved = resolve(program, {lp: parent, vals, sigs: sigs || EMPTY, cell, deps: [], pure: true});
  } catch (error) {
    if (error instanceof Unbindable) {
      cell.fail('the row function chooses its root by ' + label + ', which cannot be checked per item: ' + error.message);
      return false;
    }
    throw error;
  }
  if (isStatic(resolved)) {
    return false;
  }
  const conds = [];
  for (let i = 1; i < resolved.length; i++) {
    if (!isStatic(resolved[i])) {
      conds.push(resolved[i]);
    }
  }
  if (conds.length > 0) {
    cell.list.rootChoice(cell, conds, label);
  }
  return false;
}

/**
 * A resolved program evaluated in JS for one item (the root-choice check): `fields(src, segments)` reads a path of the
 * item (0), the previous (1) or the next one (2).
 */
function evaluateFor(node: any, read: (src: number, segments: Array<string>) => any): any {
  const op = node[0];
  switch (op) {
    case 'l':
      return node[1];
    case 'p':
      return read(node[1], node[2]);
    case 'gt':
      return read.gt !== undefined ? read.gt(node) : undefined;
    case 'fnr': {
      const args = [];
      for (let i = 4; i < node.length; i++) {
        args.push(evaluateFor(node[i], read));
      }
      return node[1].apply(node[2], args);
    }
    case 's':
      return evaluateFor(node[2], read); // a signal's value for the item: its initial value until it is written
    case 'js':
      return processorOf(node[1])(evaluateFor(node[2], read));
    case 'get':
      return getOf(evaluateFor(node[1], read), node[2]);
    case 'call': {
      const args = [];
      for (let i = 3; i < node.length; i++) {
        args.push(evaluateFor(node[i], read));
      }
      return callMethod(node[1], evaluateFor(node[2], read), args);
    }
    case 'obj': {
      const out: {[string]: any} = {};
      for (let i = 1; i < node.length; i += 2) {
        out[node[i]] = evaluateFor(node[i + 1], read);
      }
      return out;
    }
    case '?':
      return evaluateFor(node[1], read) ? evaluateFor(node[2], read) : evaluateFor(node[3], read);
    case '&&': {
      const left = evaluateFor(node[1], read);
      return left ? evaluateFor(node[2], read) : left;
    }
    case '||': {
      const left = evaluateFor(node[1], read);
      return left ? left : evaluateFor(node[2], read);
    }
    case '??': {
      const left = evaluateFor(node[1], read);
      return left != null ? left : evaluateFor(node[2], read);
    }
    default: {
      const args = [];
      for (let i = 1; i < node.length; i++) {
        args.push(evaluateFor(node[i], read));
      }
      return evaluateOp(op, args);
    }
  }
}

/**
 * A stable key of a resolved program that can hold functions (`fnr`): the call site stands for the function (the latest
 * render's function is called), everything else as JSON.
 */
function programKey(node: any): string {
  if (!Array.isArray(node)) {
    return JSON.stringify(node === undefined ? null : node);
  }
  if (node[0] === 'fnr') {
    let out = '["fnr",' + JSON.stringify(node[3]);
    for (let i = 4; i < node.length; i++) {
      out += ',' + programKey(node[i]);
    }
    return out + ']';
  }
  if (node[0] === 'l') {
    try {
      return JSON.stringify(node);
    } catch (error) {
      return '["l",?]';
    }
  }
  return '[' + node.map(programKey).join(',') + ']';
}

// ---- Props getters: a component whose props reach its views through JS the programs cannot express.

/** The render records the value of each hook the getter reads (`h[i]`); outside a cell `h` is undefined. */
function keep(h: ?Array<any>, i: number, value: any): any {
  if (h !== undefined && h !== null) {
    h[i] = value;
  }
  return value;
}

/**
 * The render records each compared hook's arguments too (`h.a[i][j]`), for the getter to check per item (`hv`). An
 * inline callback is recorded as the values it captures (`captures`, `{$c: [...]}`), as the getter passes it.
 */
function ka(h: ?Array<any>, i: number, j: number, value: any, captures?: any): any {
  if (h !== undefined && h !== null) {
    const all = ((h: any).a ??= []);
    (all[i] ??= [])[j] = captures !== undefined ? captures : value;
  }
  return value;
}

/** A hook whose arguments for an item differ from the cell's: its value would be one item's. */
class HookArgumentDiffers extends Error {
  hook: number;
  constructor(hook: number) {
    super('a hook argument differs for this item');
    this.hook = hook;
  }
}

/**
 * Two hook arguments the hook cannot tell apart: the same value, or plain arrays and objects whose entries are (a few
 * levels). A function given to the hook directly is compared by identity: it may be called while rendering (a store
 * selector reading the item). Two functions inside an object or array are the same: they are handlers the hook keeps
 * (Pressable's press config), and the catch-up render runs the row with its own item before any event reaches them.
 */
function sameArgument(a: any, b: any, depth: number): boolean {
  if (a === b || (depth > 0 && typeof a === 'function' && typeof b === 'function')) {
    return true;
  }
  if (a === null || b === null || typeof a !== 'object' || typeof b !== 'object' || depth >= 3) {
    return a !== a && b !== b; // NaN
  }
  if (Array.isArray(a)) {
    if (!Array.isArray(b) || a.length !== b.length) {
      return false;
    }
    for (let i = 0; i < a.length; i++) {
      if (!sameArgument(a[i], b[i], depth + 1)) {
        return false;
      }
    }
    return true;
  }
  const protoA = Object.getPrototypeOf(a);
  const protoB = Object.getPrototypeOf(b);
  if ((protoA !== Object.prototype && protoA !== null) || protoA !== protoB) {
    return false; // a class instance is compared by identity
  }
  const keys = Object.keys(a);
  if (keys.length !== Object.keys(b).length) {
    return false;
  }
  for (let i = 0; i < keys.length; i++) {
    if (!Object.prototype.hasOwnProperty.call(b, keys[i]) || !sameArgument(a[keys[i]], b[keys[i]], depth + 1)) {
      return false;
    }
  }
  return true;
}

/** The getter's stand-in for hook `i`: the cell's value, when `args` (the item's) are the cell's render's. */
function hv(h: any, i: number, args: Array<any>): any {
  const recorded = h != null && h.a != null ? h.a[i] : undefined;
  if (recorded !== undefined) {
    for (let j = 0; j < args.length; j++) {
      if (!sameArgument(args[j], recorded[j], 0)) {
        throw new HookArgumentDiffers(i);
      }
    }
  }
  return h != null ? h[i] : undefined;
}

/** Props a getter's site never binds: Loom's own, React's, refs. */
const NOT_BOUND = new Set(['loomProps', 'loomBind', 'loomCell', 'key', 'ref', 'forwardedRef']);

function boundProp(name: string, value: any): boolean {
  if (NOT_BOUND.has(name) || !isData(value)) {
    return false;
  }
  // A ref object (`{current}`) is not data a view shows.
  return !(value !== null && typeof value === 'object' && !Array.isArray(value) && Object.keys(value).length === 1 && 'current' in value);
}

/** A value a host prop can take: data, not a function, an instance or a signal. */
function isData(value: any): boolean {
  if (value === undefined || value === null) {
    return true;
  }
  const type = typeof value;
  if (type === 'function' || type === 'symbol') {
    return false;
  }
  if (type === 'object') {
    if (isSignal(value)) {
      return false;
    }
    const proto = Object.getPrototypeOf(value);
    return Array.isArray(value) || proto === Object.prototype || proto === null;
  }
  return true;
}

/**
 * The constant props of a getter's render in its key (the cells that render it with other constants need their own
 * getter). A prop in `args` is not one: every item replaces it, so the cell's own item must not make its key.
 */
function staticKey(statics: any, args: any): string {
  let out = '';
  for (const key in statics) {
    if (args[key] !== undefined) {
      continue;
    }
    const value = statics[key];
    if (value === null || typeof value === 'string' || typeof value === 'number' || typeof value === 'boolean') {
      out += key + '=' + String(value) + ';';
    }
  }
  return out;
}

/**
 * One props getter of a cell's render: `fn(props, h)` runs the component's render without its hooks (their values are
 * `h`) and returns, per element site, the props that read the component's props (`{s0: {...}, s1: null}`, null for a
 * site not shown). Per item, the props are this render's with the item's values (`args`, its provenance) in place.
 * Undefined when the type is in values mode, or when a hook called with a spread argument is given an item prop (its
 * value would be one item's). Every other hook is checked per item by `hv`, from the arguments it is given.
 */
function getter(parent: any, id: string, fn: (props: any, h: any) => any, statics: any, h: any, hooks: Array<any>): any {
  const cell = parent != null ? parent.cell : undefined;
  if (cell == null || cell.values) {
    return undefined;
  }
  const args = parent.args != null ? parent.args : {};
  const names = Object.keys(args);
  for (let i = 0; i < hooks.length; i++) {
    const hook = hooks[i];
    if (hook == null) {
      continue;
    }
    for (let j = 0; j < hook[1].length; j++) {
      const prop = hook[1][j];
      const used = prop === '*' ? names[0] : args[prop] !== undefined ? prop : undefined;
      if (used !== undefined) {
        cell.fail('`' + used + '` is passed to the hook `' + hook[0] + '`, whose value would be one item\'s (use useMemo, or a signal)');
        return undefined;
      }
    }
  }
  const G = {
    cell,
    hooks,
    list: cell.list,
    // Per item type: a getter's tree (`$r`) and statics are the ones a cell of that type rendered, and only items of that
    // type read it (each type's own slots).
    key: getterKey(cell.type + '|' + id + '|' + JSON.stringify(args) + '|' + staticKey(statics, args)),
    fn,
    statics,
    h,
    args,
    show: parent.show,
    rendered: undefined,
    cacheIndex: -1,
    cacheItem: undefined,
    cacheOut: undefined,
  };
  cell.list.registerGetter(G);
  return G;
}

function runGetter(G: any, props: any): any {
  try {
    const out = G.fn(props, G.h);
    return out == null ? null : out;
  } catch (error) {
    if (error instanceof HookArgumentDiffers) {
      const hook = G.hooks[error.hook];
      G.cell.fail('an item gives the hook `' + (hook != null ? hook[0] : '?') + '` other arguments than the cell\'s render, so its value would be one item\'s (use useMemo, or a signal)');
    } else {
      G.cell.fail('a props getter threw: ' + (error != null && error.message != null ? error.message : String(error)));
    }
    return null;
  }
}

/** The sites of the render the cell made (its own item). */
function renderedOut(G: any): any {
  if (G.rendered === undefined) {
    G.rendered = runGetter(G, G.statics);
  }
  return G.rendered;
}

/** The sites for the item at `index` (`read` reads its paths). One item at a time is cached. */
function getterOut(G: any, index: number, item: any, read: any): any {
  if (G.cacheIndex === index && G.cacheItem === item) {
    return G.cacheOut;
  }
  const props = {...G.statics};
  for (const name in G.args) {
    props[name] = evaluateFor(G.args[name], read);
  }
  const out = runGetter(G, props);
  G.cacheIndex = index;
  G.cacheItem = item;
  G.cacheOut = out;
  return out;
}

/** The binding names of one site's props: style keys one by one, the text, every other data prop. */
function siteNames(site: any, out: Set<string>): void {
  if (site == null) {
    return;
  }
  for (const name in site) {
    if (name === 'style') {
      addStyleNames(site.style, out, null);
    } else if (!out.has(name) && boundProp(name, site[name])) {
      out.add(name);
    }
  }
}

const styleNames: Map<string, string> = new Map();
function styleName(key: string): string {
  let name = styleNames.get(key);
  if (name === undefined) {
    name = 'style.' + key;
    styleNames.set(key, name);
  }
  return name;
}

/**
 * The `style.<key>` names of the data keys of `flatten(style)`, without building it: entries are read last to first, so
 * a key's first sighting is its flattened value; `rejected` holds the keys whose flattened value is not data.
 */
function addStyleNames(style: any, out: Set<string>, rejected: ?Set<string>): ?Set<string> {
  if (Array.isArray(style)) {
    for (let i = style.length - 1; i >= 0; i--) {
      rejected = addStyleNames(style[i], out, rejected);
    }
    return rejected;
  }
  const flat = typeof style === 'number' ? flatten(style) : style;
  if (flat == null || typeof flat !== 'object') {
    return rejected;
  }
  for (const key in flat) {
    const name = styleName(key);
    if (out.has(name) || (rejected != null && rejected.has(key))) {
      continue;
    }
    if (isData(flat[key])) {
      out.add(name);
    } else {
      if (rejected == null) {
        rejected = new Set();
      }
      rejected.add(key);
    }
  }
  return rejected;
}

const NO_STYLE_VALUE = {};

/** `flatten(style)[key]`, without building the flattened style. */
function styleValue(style: any, key: string): any {
  const value = lastStyleValue(style, key);
  return value === NO_STYLE_VALUE ? undefined : value;
}

function lastStyleValue(style: any, key: string): any {
  if (Array.isArray(style)) {
    for (let i = style.length - 1; i >= 0; i--) {
      const value = lastStyleValue(style[i], key);
      if (value !== NO_STYLE_VALUE) {
        return value;
      }
    }
    return NO_STYLE_VALUE;
  }
  const flat = typeof style === 'number' ? flatten(style) : style;
  return flat != null && typeof flat === 'object' && key in flat ? flat[key] : NO_STYLE_VALUE;
}

/**
 * A getter's identity, short: the long form (type, call site, argument provenance, statics) is built once per cell
 * render, and its short id is what the getter's programs carry, so every binding of every cell does not copy and
 * compare the long string again.
 */
const getterKeys: Map<string, string> = new Map();
function getterKey(long: string): string {
  let key = getterKeys.get(long);
  if (key === undefined) {
    key = 'g' + getterKeys.size;
    getterKeys.set(long, key);
  }
  return key;
}

/**
 * The program of one site binding name (`style.width` reads the flattened style): one array per getter, site and name,
 * never changed, so every cell binding it shares it and the type's binding template compares it by identity.
 */
const sitePrograms: Map<string, Array<Map<string, Array<any>>>> = new Map();
function siteProgram(key: string, k: number, name: string): Array<any> {
  let sites = sitePrograms.get(key);
  if (sites === undefined) {
    sites = [];
    sitePrograms.set(key, sites);
  }
  let programs = sites[k];
  if (programs === undefined) {
    programs = new Map();
    sites[k] = programs;
  }
  let program = programs.get(name);
  if (program === undefined) {
    program = name.startsWith('style.') ? ['gt', key, k, 'style', name.slice(6)] : ['gt', key, k, name];
    programs.set(name, program);
  }
  return program;
}

function displayEntry(G: any, k: number, flags: number): ?Array<any> {
  let show = flags & 1 ? ['gt', G.key, k, '$shown'] : undefined;
  if (flags & 2 && G.show !== undefined) {
    show = show !== undefined ? ['&&', G.show, show] : G.show;
  }
  return show !== undefined ? ['style.display', showEntry(show)] : undefined;
}

/** The bindings of a host element of a getter's render (its `loomBind`). */
function gb(G: any, k: number, flags: number): any {
  if (G === undefined) {
    return undefined;
  }
  const names = G.list.getterNames(G.key, k);
  siteNames(renderedOut(G) != null ? renderedOut(G)['s' + k] : null, names);
  const entries: Array<any> = [];
  for (const name of names) {
    entries.push([name, siteProgram(G.key, k, name)]);
  }
  const display = displayEntry(G, k, flags);
  if (display != null) {
    entries.push(display);
  }
  if (entries.length === 0) {
    return undefined;
  }
  (entries: any).getterSite = {key: G.key, k};
  return {cell: G.cell, entries};
}

/** The provenance a child of a getter's render receives: each of its props as a value of the getter. */
function glp(G: any, k: number, Comp: any, flags: number, names: Array<string>): any {
  if (G === undefined) {
    return undefined;
  }
  const out = renderedOut(G);
  const site = out != null ? out['s' + k] : null;
  const bindable = bindableOf(Comp);
  if (bindable === 'host') {
    // A native component: its props are host props (style keys one by one), found as items show them.
    const found = G.list.getterNames(G.key, k);
    siteNames(site, found);
    const rewrites = typeof Comp === 'string' ? null : (Comp.loomHostRewrites ?? Comp.render?.loomHostRewrites);
    if (rewrites != null) {
      for (const name of found) {
        if (rewrites[name] === true) {
          G.cell.fail('`' + nameOf(Comp) + '` rewrites `' + name + '` before its native view, so it cannot be bound per item');
          return undefined;
        }
      }
    }
    const args: {[string]: any} = {};
    for (const name of found) {
      args[name] = siteProgram(G.key, k, name);
    }
    const display = displayEntry(G, k, flags);
    return {cell: G.cell, args, show: display != null ? display[1][1] : undefined, host: true, getterSite: {key: G.key, k}};
  }
  const args: {[string]: any} = {};
  const keys = new Set(names);
  if (site != null) {
    for (const name in site) {
      if (boundProp(name, site[name])) {
        keys.add(name);
      }
    }
  }
  for (const name of keys) {
    args[name] = ['gt', G.key, k, name];
  }
  let show = flags & 1 ? ['gt', G.key, k, '$shown'] : undefined;
  if (flags & 2 && G.show !== undefined) {
    show = show !== undefined ? ['&&', G.show, show] : G.show;
  }
  if (keys.size === 0 && show === undefined) {
    return undefined;
  }
  const cell = G.cell;
  if (bindable == null) {
    cell.fail('`' + nameOf(Comp) + '` gets item data but is not compiled for LoomList (a class component?)');
    return undefined;
  }
  for (const name in args) {
    const verdict = bindable[name];
    if (typeof verdict === 'string') {
      cell.fail('`' + nameOf(Comp) + '`: ' + verdict);
      return undefined;
    }
    if (verdict !== true && bindable['*'] !== undefined) {
      cell.fail('`' + nameOf(Comp) + '`: ' + bindable['*']);
      return undefined;
    }
  }
  if (show !== undefined && bindable.__root !== true) {
    cell.fail('`' + nameOf(Comp) + '` is shown for some items only and has no root view to hide');
    return undefined;
  }
  if (bindable.__adapter !== undefined) {
    return {cell, args, show, adapter: bindable.__adapter};
  }
  return {cell, args, show};
}

function mark(fn: any, bindable: any): any {
  fn.loomBindable = bindable;
  return fn;
}

const EMPTY: Array<any> = [];

// ---- Item-scoped signals: one signal per (item, call site), whichever cell shows the item.

/**
 * `useLoomSignal` / `useLoomComputed` inside a cell. `site` is the call site's id plus its occurrence in the cell, so
 * two Avatars of one row stay distinct and every cell of a type uses the same ids.
 */
function itemSignal(cell: any, site: string, initial: any, init: any): any {
  const list = cell.list;
  const key = cell.renderedKey;
  const store = cell.values ? list.valueSignals : list.itemSignals;
  const id = key + '|' + site;
  let sig = store.get(id);
  if (sig === undefined) {
    sig = makeSignal(initial);
    if (!cell.values) {
      const program = ['s', site, init !== undefined ? init : lit(initial)];
      sig.loomItem = {cell, key, site, program};
      // A write reaches native for whichever cell shows the item now (or none: it is used when one binds it).
      sig.subscribe(value => list.signalWritten(key, site, value));
    }
    store.set(id, sig);
    list.trackSignal(key, id);
  }
  return sig;
}

/**
 * `useLoomSignal(init, {scope: 'cell'})` inside a cell: one signal per cell and call site. It starts over at `init`
 * whenever the cell shows another item: native clears it when it binds the item (LoomListController.cpp `bindCell`), JS
 * when the cell renders for it. Bindings read it as `['c', site, init]`.
 */
function cellSignal(cell: any, site: string, initial: any, init: any): any {
  const key = cell.renderedKey;
  let entry = cell.cellSignals.get(site);
  if (entry === undefined) {
    const sig = makeSignal(initial);
    const created = {sig, key, resetting: false};
    entry = created;
    if (!cell.values) {
      sig.loomItem = {cell, key, site, program: ['c', site, init !== undefined ? init : lit(initial)]};
      sig.subscribe(value => {
        if (!created.resetting) {
          cell.list.cellSignalWritten(cell, created.key, site, value);
        }
      });
    }
    cell.cellSignals.set(site, entry);
  } else if (entry.key !== key) {
    // Another item: the value starts over (native already reset its copy when it bound the item).
    entry.key = key;
    if (entry.sig.loomItem !== undefined) {
      entry.sig.loomItem.key = key;
    }
    entry.resetting = true;
    try {
      entry.sig.value = initial;
    } finally {
      entry.resetting = false;
    }
  }
  return entry.sig;
}

function itemComputed(cell: any, site: string, fn: () => any, program: any): any {
  const list = cell.list;
  const key = cell.renderedKey;
  const store = cell.values ? list.valueSignals : list.itemSignals;
  const id = key + '|' + site;
  let sig = store.get(id);
  if (sig === undefined) {
    if (!cell.values && program === undefined) {
      cell.fail('a `useLoomComputed` in a row is not a form the compiler can translate (a choice, a visibility or a concatenation over signals and item fields)');
    }
    sig = makeComputed(fn);
    if (!cell.values && program !== undefined) {
      sig.loomItem = {cell, key, site, program};
    }
    store.set(id, sig);
    list.trackSignal(key, id);
  }
  return sig;
}

// ---- Adapters: library components the compiler does not see, bound by what they do with their props.

/**
 * Processors: values JS computes per item for a native prop (`['js', name, path]` becomes a processed field). Each
 * must be a pure function of the value.
 */
const processors: Map<string, (value: any) => any> = new Map();

function processorOf(name: string): (value: any) => any {
  const fn = processors.get(name);
  if (fn === undefined) {
    return fail('an unknown value processor `' + name + '`');
  }
  return fn;
}

const adapters: Map<any, any> = new Map();
let builtinsRegistered = false;

/**
 * Makes a library component bindable in LoomList rows. `props` says, per prop, `true` (it follows the item through
 * the adapter) or a reason it cannot; `host(provenance, hostProps)` runs on the component's native view with the
 * props it rendered and returns the bindings of that view (`[key, program]`, `style.<key>` for a style key), throwing
 * (`fail`) for a form it cannot express. The view must receive the component's `loomProps` (most pass unknown props
 * through to their native view).
 */
function registerListAdapter(Comp: any, adapter: {props: {[string]: true | string}, rest?: string, host: (provenance: any, props: any) => Array<any>}): void {
  const bindable: {[string]: any} = {...adapter.props, __root: true, __adapter: adapter};
  if (adapter.rest !== undefined) {
    bindable['*'] = adapter.rest;
  }
  adapters.set(Comp, bindable);
}

function registerProcessor(name: string, fn: (value: any) => any): void {
  processors.set(name, fn);
}

function adapterOf(Comp: any): any {
  if (!builtinsRegistered) {
    builtinsRegistered = true;
    registerBuiltins();
  }
  return adapters.get(Comp);
}

function flatten(style: any): any {
  if (Array.isArray(style)) {
    const out = {};
    for (let i = 0; i < style.length; i++) {
      Object.assign(out, flatten(style[i]));
    }
    return out;
  }
  if (typeof style === 'number') {
    return require('react-native').StyleSheet.flatten(style) ?? {};
  }
  return style ?? {};
}

function registerBuiltins(): void {
  // None: library components compile like app code (props getters). Adapters are for what the compiler cannot follow.
}

let LoomHooks = null;

/** The compiler's merged `useLoomSignal` calls (babel/listBind.js `mergeSignalHooks`). */
function signals() {
  if (LoomHooks === null) {
    LoomHooks = require('../Renderer/loom/LoomHooks');
  }
  return LoomHooks.useLoomSignals.apply(null, arguments);
}

module.exports = {
  ItemScope,
  noteList,
  listsActive,
  signals,
  hb,
  lp,
  prog,
  dyn,
  choice,
  keep,
  ka,
  hv,
  getter,
  renderedOut,
  gb,
  glp,
  getterOut,
  siteNames,
  styleValue,
  siteProgram,
  flatten,
  isData,
  evaluateFor,
  programKey,
  mark,
  text,
  itemSignal,
  cellSignal,
  itemComputed,
  resolve,
  bindableOf,
  registerListAdapter,
  registerProcessor,
  processorOf,
  Unbindable,
};
