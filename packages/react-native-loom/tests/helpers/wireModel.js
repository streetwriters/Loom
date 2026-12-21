/**
 * A reader for the JS renderer's commit buffer (the format LoomCommitFormat.h defines), in JavaScript: it decodes what
 * `loomCommit` receives, templates included, into a tree of views (type, props, style, text, children), so a test can
 * compare what the writer sends for two ways of mounting the same blocks. It follows LoomCommitReader.cpp op by op.
 */
'use strict';

const K_NUMBER = 0;
const K_TRUE = 1;
const K_FALSE = 2;
const K_RESET = 3;
const K_STRING = 4;
const K_SIDE = 5;
const K_STYLE_REF = 6;

const T_INLINE = 1;
const T_FULL_PROPS = 2;
const T_STYLE_DYNAMIC = 4;
const T_DYNAMIC_PROPS = 8;
const T_OWN_HANDLE = 16;
const T_DYNAMIC_TEXT = 32;
const ROOT_EXTRAS = 1 << 30;

function createReader() {
  const keys = [''];
  const types = [''];
  const strings = [''];
  const styles = [];
  const templates = [null];
  const nodes = new Map();
  const counts = {};
  const count = name => {
    counts[name] = (counts[name] ?? 0) + 1;
  };

  function node(tag) {
    let n = nodes.get(tag);
    if (n === undefined) {
      n = {tag, type: null, text: null, props: {}, style: {}, children: [], parent: null, hidden: false};
      nodes.set(tag, n);
    }
    return n;
  }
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

  function cursor(array, length, side) {
    let at = 0;
    const next = () => {
      if (at >= length) throw new Error('the buffer ends inside an op');
      return array[at++];
    };
    const entry = () => {
      const slot = next();
      const value = next();
      const kind = slot & 7;
      const key = keys[Math.floor(slot / 8)];
      switch (kind) {
        case K_NUMBER:
          return {key, value};
        case K_TRUE:
          return {key, value: true};
        case K_FALSE:
          return {key, value: false};
        case K_RESET:
          return {key, reset: true};
        case K_STRING:
          return {key, value: strings[value]};
        case K_SIDE:
          return {key, value: side[value]};
        case K_STYLE_REF:
          if (styles[value] == null) throw new Error(`style ${value} is not defined`);
          return {key, style: styles[value]};
        default:
          throw new Error(`entry kind ${kind}`);
      }
    };
    const entries = n => {
      if (!(n >= 0)) throw new Error('an entry count is negative');
      const out = [];
      for (let i = 0; i < n; i++) out.push(entry());
      return out;
    };
    return {next, entry, entries, done: () => at >= length, side};
  }

  function applyEntries(target, list) {
    for (const e of list) {
      if (e.style !== undefined) applyEntries(target, e.style);
      else if (e.reset) delete target[e.key];
      else target[e.key] = e.value;
    }
  }

  function defineTemplate(c) {
    const id = c.next();
    const n = c.next();
    const list = [];
    for (let i = 0; i < n; i++) {
      const kind = c.next();
      if (kind === 0) {
        const typeId = c.next();
        const parentIndex = c.next();
        const handleSource = c.next();
        const flags = c.next();
        if (!(typeId > 0 && typeId < types.length)) throw new Error('a template uses a type before it is defined');
        if (handleSource < 0 || handleSource > i) throw new Error('a template node takes its handle from a later node');
        const props = c.entries(c.next());
        const style = c.entries(c.next());
        const text = c.next();
        list.push({kind, typeId, parentIndex, flags, props, style, text: text >= 0 ? c.side[text] : null});
      } else if (kind === 1) {
        const parentIndex = c.next();
        const flags = c.next();
        const text = c.next();
        list.push({kind, parentIndex, flags, text: text >= 0 ? c.side[text] : null});
      } else if (kind === 2) {
        list.push({kind});
      } else {
        throw new Error(`template node kind ${kind}`);
      }
      const last = list[i];
      if (last.kind !== 2 && (last.parentIndex >= i || (i > 0 && last.parentIndex < 0))) {
        throw new Error("a template node's parent does not come before it");
      }
    }
    if (id === templates.length) templates.push(list);
    else if (id > templates.length) throw new Error('a template is defined out of order');
  }

  function define(c) {
    while (!c.done()) {
      const code = c.next();
      switch (code) {
        case 1: {
          const id = c.next();
          const name = c.side[c.next()];
          if (id === keys.length) keys.push(name);
          break;
        }
        case 2: {
          const id = c.next();
          const name = c.side[c.next()];
          if (id === types.length) types.push(name);
          break;
        }
        case 3: {
          const id = c.next();
          const text = c.side[c.next()];
          if (id === strings.length) strings.push(text);
          break;
        }
        case 4: {
          const id = c.next();
          const list = c.entries(c.next());
          if (styles[id] == null) styles[id] = list;
          break;
        }
        case 15:
          defineTemplate(c);
          break;
        case 17:
          c.next();
          c.next();
          break;
        default:
          throw new Error(`an op other than a definition in the definitions: ${code}`);
      }
    }
  }

  function propsBlock(c, n, creating) {
    const props = c.entries(c.next());
    const styleCount = c.next();
    let style = null;
    let delta = false;
    if (styleCount <= -2) {
      delta = true;
      style = c.entries(-styleCount - 2);
    } else if (styleCount >= 0) {
      style = c.entries(styleCount);
    }
    applyEntries(n.props, props);
    if (style !== null) {
      if (!delta) n.style = {};
      applyEntries(n.style, style);
    }
    if (creating) count('props');
  }

  function create(tag, typeId, parent, textValue) {
    const n = node(tag);
    n.type = types[typeId];
    if (parent !== 0) attach(node(parent), n);
    if (textValue !== null) {
      const t = node(tag + 2);
      t.text = textValue;
      attach(n, t);
    }
    return n;
  }

  function instantiate(c) {
    const idWord = c.next();
    const extras = (idWord & ROOT_EXTRAS) !== 0;
    const id = idWord & ~ROOT_EXTRAS;
    const base = c.next();
    const parentTag = c.next();
    c.next(); // the root's handle
    const list = templates[id];
    if (id === 0 || list == null) throw new Error('an instance of a template that is not defined');
    count('instantiate');
    if (extras) count('rootExtras');
    for (let i = 0; i < list.length; i++) {
      const t = list[i];
      const tag = base + 2 * i;
      const parent = i === 0 ? parentTag : base + 2 * t.parentIndex;
      if (t.kind === 2) continue;
      if (t.kind === 1) {
        const text = (t.flags & T_DYNAMIC_TEXT) !== 0 ? c.side[c.next()] : t.text;
        const n = node(tag);
        n.text = text;
        if (parent !== 0) attach(node(parent), n);
        continue;
      }
      if (i > 0 && (t.flags & T_OWN_HANDLE) !== 0) c.next();
      const n = create(tag, t.typeId, parent, null);
      count(`flags${t.flags}`);
      if ((t.flags & T_FULL_PROPS) !== 0) {
        propsBlock(c, n, true);
        count('fullProps');
      } else {
        const props = [...t.props];
        if ((t.flags & T_DYNAMIC_PROPS) !== 0) {
          props.push(...c.entries(c.next()));
          count('dynamicProps');
        }
        if (extras && i === 0) props.push(...c.entries(c.next()));
        applyEntries(n.props, props);
        let style = t.style;
        if ((t.flags & T_STYLE_DYNAMIC) !== 0) {
          style = c.entries(c.next());
          count('dynamicStyle');
        }
        n.style = {};
        applyEntries(n.style, style);
      }
      if ((t.flags & T_INLINE) !== 0) {
        const text = (t.flags & T_DYNAMIC_TEXT) !== 0 ? c.side[c.next()] : t.text;
        const child = node(tag + 2);
        child.text = text;
        attach(n, child);
      }
    }
  }

  function ops(c) {
    while (!c.done()) {
      const code = c.next();
      count(`op${code}`);
      switch (code) {
        case 5: {
          const tag = c.next();
          const word = c.next();
          const handle = c.next();
          void handle;
          const parent = (word & 1) !== 0 ? c.next() : 0;
          const text = (word & 2) !== 0 ? c.side[c.next()] : null;
          const typeId = word >> 2;
          if (!(typeId > 0 && typeId < types.length)) throw new Error('a type is used before it is defined');
          const n = create(tag, typeId, parent, text);
          propsBlock(c, n, true);
          break;
        }
        case 6: {
          const tag = c.next();
          const word = c.next();
          const n = node(tag);
          n.text = c.side[word >> 1];
          if ((word & 1) !== 0) attach(node(c.next()), n);
          break;
        }
        case 7: {
          const n = node(c.next());
          propsBlock(c, n, false);
          break;
        }
        case 8: {
          const tag = c.next();
          node(tag).text = c.side[c.next()];
          break;
        }
        case 9: {
          const parent = c.next();
          attach(node(parent), node(c.next()));
          break;
        }
        case 10: {
          const parent = c.next();
          const child = c.next();
          attach(node(parent), node(child), node(c.next()));
          break;
        }
        case 11: {
          c.next();
          detach(node(c.next()));
          break;
        }
        case 12:
          node(c.next()).hidden = true;
          break;
        case 13:
          node(c.next()).hidden = false;
          break;
        case 16:
          instantiate(c);
          break;
        default:
          throw new Error(`an unknown, reserved or misplaced opcode ${code}`);
      }
    }
  }

  return {
    /** The arguments of `loomCommit(rootTag, defsBuffer, defsLength, opsBuffer, opsLength, side)`. */
    commit(rootTag, defsBuffer, defsLength, opsBuffer, opsLength, side) {
      const sideCopy = side.slice();
      define(cursor(new Float64Array(defsBuffer, 0, defsLength), defsLength, sideCopy));
      ops(cursor(new Float64Array(opsBuffer, 0, opsLength), opsLength, sideCopy));
    },
    /** The views under `rootTag`, as `[type, props, style, hidden, ...children]` and strings for texts. */
    tree(rootTag) {
      const convert = n => {
        if (n.type === null) return n.text ?? '';
        return [n.type, JSON.stringify(sorted(n.props)), JSON.stringify(sorted(n.style)), n.hidden, ...n.children.map(convert)];
      };
      const root = nodes.get(rootTag);
      return root === undefined ? [] : root.children.map(convert);
    },
    /** The same views as plain JSON: `{type, props, style, hidden, children}`, a string for a text. */
    snapshot(rootTag) {
      const convert = n =>
        n.type === null
          ? n.text ?? ''
          : {type: n.type, props: sorted(n.props), style: sorted(n.style), hidden: n.hidden, children: n.children.map(convert)};
      const root = nodes.get(rootTag);
      return root === undefined ? [] : root.children.map(convert);
    },
    counts,
  };
}

function sorted(object) {
  const out = {};
  for (const key of Object.keys(object).sort()) out[key] = object[key];
  return out;
}

module.exports = {createReader};
