/**
 * A recording wrapper for the real LoomBuffer, for the renderer fuzzers: every create, insert, remove, text, hide and props
 * write also updates a model of the native views (the tree the committed ops describe), which the fuzzers compare with
 * the tree React's own test renderer produces. `jest.mock('../LoomBuffer', () => require('<helpers>/fuzzModel').recorder(jest.requireActual('../LoomBuffer')))`.
 */
'use strict';

// On the global: the harness resets the module registry for every seed, and the model must survive it.
const model = (global.__loomFuzzModel ??= {nodes: new Map(), roots: new Map(), side: new Map(), types: new Map(), lastCreated: null});


function recorder(actual) {
  const node = tag => {
    let n = model.nodes.get(tag);
    if (n === undefined) {
      n = {tag, type: null, text: null, children: [], parent: null, hidden: false};
      model.nodes.set(tag, n);
    }
    return n;
  };
  const container = tag => {
    let n = model.nodes.get(tag);
    if (n === undefined) {
      n = {tag, type: 'root', text: null, children: [], parent: null, hidden: false};
      model.nodes.set(tag, n);
    }
    return n;
  };
  const detach = child => {
    if (child.parent !== null) {
      child.parent.children = child.parent.children.filter(c => c !== child);
      child.parent = null;
    }
  };
  const attach = (parent, child, before) => {
    detach(child);
    child.parent = parent;
    const at = before === undefined ? -1 : parent.children.indexOf(before);
    if (at < 0) parent.children.push(child);
    else parent.children.splice(at, 0, child);
  };
  return {
    ...actual,
    sideIndex(value) {
      const index = actual.sideIndex(value);
      model.side.set(index, value);
      return index;
    },
    defineType(name) {
      const id = actual.defineType(name);
      model.types.set(id, name);
      return id;
    },
    writeCreate(tag, typeId, handle, parent, text) {
      const n = node(tag);
      n.type = model.types.get(typeId);
      n.props = {};
      model.lastCreated = n;
      if (parent !== 0) attach(node(parent), n);
      if (text !== -1) {
        const t = node(tag + 2);
        t.text = model.side.get(text);
        attach(n, t);
      }
      return actual.writeCreate(tag, typeId, handle, parent, text);
    },
    writeProps(type, props) {
      model.lastCreated.props = {...props};
      return actual.writeProps(type, props);
    },
    writeUpdate(instance, oldProps, newProps) {
      node(instance.nativeTag).props = {...newProps};
      return actual.writeUpdate(instance, oldProps, newProps);
    },
    writeCreateText(tag, text, parent) {
      const n = node(tag);
      n.text = model.side.get(text);
      if (parent !== 0) attach(node(parent), n);
      return actual.writeCreateText(tag, text, parent);
    },
    writeOp(op, a, b, c) {
      switch (op) {
        case actual.OP_APPEND:
          attach(model.roots.has(a) ? container(a) : node(a), node(b));
          break;
        case actual.OP_INSERT:
          attach(model.roots.has(a) ? container(a) : node(a), node(b), node(c));
          break;
        case actual.OP_REMOVE:
          detach(node(b));
          break;
        case actual.OP_TEXT:
          node(a).text = model.side.get(b);
          break;
        case actual.OP_HIDE:
          node(a).hidden = true;
          break;
        case actual.OP_UNHIDE:
          node(a).hidden = false;
          break;
      }
      return actual.writeOp(op, a, b, c);
    },
    commit() {
      return actual.commit(...arguments);
    },
  };
}

module.exports = {model, recorder};
