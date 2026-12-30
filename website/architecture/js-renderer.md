---
aside: false
---

# The JS renderer

The Loom JS renderer (`loom-js`) replaces React Native's `ReactFabric`. React's reconciler
(`react-reconciler`) drives a small host config of Loom's own, which writes each commit into numeric
buffers and sends them to native in one call, `loomCommit`. This page explains that host config,
the buffer format and what native does with it. For turning it on and what changes for apps, see
the [guide](/docs/rendering/js-renderer).

<LoomDiagram name="jsrflow" />

## The idea in one example

Fabric's renderer calls native once per node, during render and again at commit:

```js
// ReactFabric, mounting <View style={s.card}><Text>Hello</Text></View>
const text = createNode(4, 'RCTText', root, {}, fiberText);        // a JSI call
const raw = createNode(6, 'RCTRawText', root, {text: 'Hello'}, …); // a JSI call, props as an object
appendChild(text, raw);                                             // a JSI call
const view = createNode(2, 'RCTView', root, {style: …}, fiberView); // flattened style object
appendChild(view, text);
completeRoot(root, createChildSet(…));
```

Loom's host config only builds JavaScript objects while React renders. At commit it writes numbers
into a reused buffer, then makes one call:

```text
loomCommit(rootTag=1, defs, ops, side)

defs  DEFINE_TYPE   1 "RCTView"
      DEFINE_TYPE   2 "RCTText"
      DEFINE_STYLE  1 {borderRadius: 8, padding: 12}     # s.card, sent once per runtime
ops   CREATE  tag=2  type=1                 props{style: STYLE_REF 1}
      CREATE  tag=4  type=2  parent=2       inline text side[0]   # raw text child is tag 6
      APPEND  parent=1  child=2
side  ["Hello"]
```

A later update writes only what changed. For example, `TEXT tag=4 side[0]` when the string changes,
or an `UPDATE` with one entry when a prop does.

The rules behind the design:
- **One crossing per commit.** No native call per node, during render or commit.
- **Work runs where it is cheapest.** JavaScript has both prop objects, so it decides what changed.
  C++ has typed values, so it merges and diffs styles.
- **JavaScript allocates nothing per update** beyond what React allocates: no payload object, no
  flattened style, no clone.

## Files

| Part | File |
|---|---|
| Renderer exports: `render`, `stopSurface`, `createPortal`, roots, error handlers | `LoomRenderer.js` |
| Host config: the reconciler's mutation-mode hooks, placement, flush | `LoomHostConfig.js` |
| Instances, type records, the tag allocator, root containers | `LoomTypes.js` |
| Buffer writer: opcodes, definitions, string interning, props blocks, styles | `LoomBuffer.js` |
| Registered style IDs, set by Loom's `StyleSheet.create` | `LoomStyleIds.js` |
| Every React Native module the renderer imports, in one file | `LoomRNContract.js` |
| Reading the `jsRenderer` setting | `LoomSelect.js` |
| Events | `LoomEvents.js`, `LoomResponder.js` and others ([JS events](/architecture/js-events)) |
| Inspector data (development only) | `LoomInspector.js` |
| JSX runtime: `View` and `Text` as host elements, folded blocks | `LoomJsxRuntime.js`, `LoomBlock.js`, `LoomBlockRuntime.js` |
| Native: the format, the reader, the apply step, the JSI entry | `LoomCommitFormat.h`, `LoomCommitReader.cpp`, `LoomCommitApply.cpp`, `LoomBindingLoomCommit.cpp` |

## How it is selected

React Native always loads `Libraries/Renderer/shims/ReactFabric.js` as its renderer. Loom's version
of that file picks one, once, before React loads:

```js
if (require('../loom/LoomSelect').isEnabled()) {      // the renderer the bundle was built with
  ReactFabric = require('../loom/LoomRenderer');
} else if (__DEV__) {
  ReactFabric = require('../implementations/ReactFabric-dev');
} else {
  ReactFabric = require('../implementations/ReactFabric-prod');
}
```

Only the renderer the app chose is in the bundle (Metro resolves the other to an empty module), and nothing in the app imports either directly. The same check
decides whether `StyleSheet.create` registers style IDs and whether the JSX runtime turns `View` and
`Text` into host elements.

`withLoom` (`integration/metro.js`) wires the build:
- **The renderer gets Loom's own `react-reconciler`,** pinned to 0.34.0. `lib/jsRenderer.js` throws
  if the version differs.
- **That reconciler gets the app's `react` and `scheduler`,** never another copy. The scheduler must
  be `index.native.js`.
- **Outside the renderer, `react/jsx-runtime` resolves to `LoomJsxRuntime.js`.**

## Instances

A host instance is a plain object. Its field names are those of Fabric's `canonical` object, so code
that reads `fiber.stateNode.node`, `stateNode.canonical.nativeTag` or `currentProps` keeps working:

```js
Instance     {nativeTag, type, currentProps, propCount, internalInstanceHandle,
              placed, hidden, children, publicInstance, container, _node}
TextInstance {nativeTag, text, internalInstanceHandle, placed, hidden, publicInstance, container, _node}
```

- **`nativeTag`** is allocated in JavaScript, starting at 2 and stepping by 2, and never reused. A
  text view takes two slots, because its raw text child gets `tag + 2`.
- **`placed`** means the node's `CREATE` has been written. Until then, `children` holds its pending
  children.
- **`node`, `canonical` and `viewConfig`** are getters on the prototype, so they cost nothing per
  instance. `node` creates the native handle the first time it is read
  ([Node handles](#node-handles)).

Each host type gets one **type record**, built from its view config:

```js
{id, name, viewConfig,
 attrs,     // prop name → key ID; a prop missing here is never sent
 process,   // processColor, transform, ... from the view config
 diffs}     // custom diff functions (insets, points, sizes, matrices)
```

Key IDs are global: an attribute has one ID in every type and in the shared style table. A nested
attribute set other than `style` is dropped, with a development error.

## The host config

The host config runs in mutation mode, and nothing reaches native during render. A fiber that React
renders and then throws away was never written, so it costs native nothing.

| Hook | What it does |
|---|---|
| `createInstance`, `createTextInstance` | Build the JavaScript instance only |
| `appendInitialChild` | Push onto the parent's pending `children` |
| `appendChild`, `insertBefore` (and the container variants) | An unplaced child writes its whole subtree; a placed one is moved with `APPEND` or `INSERT` |
| `removeChild`, `removeChildFromContainer` | `REMOVE` |
| `commitUpdate` | Diff the props and write an `UPDATE`, or nothing |
| `commitTextUpdate` | `TEXT` |
| `hideInstance`, `unhideInstance` | `HIDE`, `UNHIDE`, or a flag on an unplaced node |
| `resetAfterCommit` | Flush: one `loomCommit` |
| `getChildHostContext` | `{isInAParentText}`, which picks `RCTText` or `RCTVirtualText` |

A string outside a `<Text>` logs `Text strings must be rendered within a <Text> component.` in
development and doesn't throw.

**Placement writes a whole subtree at once.** When React inserts an unplaced node, a depth-first walk
writes it:
- one `CREATE` per element, carrying its parent's tag, so a new subtree needs no `APPEND` inside it;
- one `CREATE_TEXT` per string;
- a `HIDE` right after the create of a node marked hidden.

A text view whose only child is a string carries that string in its own `CREATE`. The root of the
subtree is then attached by the `APPEND` or `INSERT` of the hook that placed it.

**Hidden state is separate from props.** A placed node gets `HIDE` and `UNHIDE`, which native treats
as idempotent. A node that isn't placed yet just gets a flag, and the subtree walk adds the `HIDE`.
That case comes up with `<Activity mode="hidden">` mounted inside a new parent, where the visibility
effect runs before the ancestor is placed. A hidden raw text node is left out of its paragraph.

**Flushing.** `resetAfterCommit` does nothing when nothing was written. Otherwise it resets the
writer first and then calls `loomCommit`, so a call that throws never replays its ops. Signal
bindings write into the same buffer and flush from a microtask. If React's commit got there first,
the microtask finds nothing to send.

**Roots and portals.** Every root is concurrent, and `render`'s `concurrentRoot` argument is ignored.
A container is `{containerTag, publicInstance}`, one per root. A portal must target the tag of the
root that renders it, so its ops belong to that root's commit.

**Exports.** These are served at the `ReactFabric` shim path:
- `render`, `stopSurface`, `unmountComponentAtNode`, `createPortal`;
- `dispatchCommand`, `sendAccessibilityEvent`;
- `findNodeHandle`, `findHostInstance_DEPRECATED`;
- `getNodeFromInternalInstanceHandle`, `getPublicInstanceFromInternalInstanceHandle`,
  `getPublicInstanceFromRootTag`.

React DevTools and Fast Refresh attach through `injectIntoDevTools`, which reports
`rendererPackageName: 'react-native-renderer'`.

## The commit buffer

<LoomDiagram name="jsrbuffer" />

```js
loomCommit(rootTag, defsBuffer, defsLength, opsBuffer, opsLength, side)
```

| Part | Holds |
|---|---|
| `defs` (`Float64Array`) | Definitions first needed since the last commit |
| `ops` (`Float64Array`) | The tree and prop ops of this commit |
| `side` (array) | Values that aren't numbers: names, text, fibers, objects, long strings |

How the buffers are handled:
- **They're reused across commits** and doubled when full. `side` is cleared after each call.
- **Definitions come first.** Native reads all of `defs` before the first op, so an op can use a
  definition from its own commit.
- **Definitions never need resending.** Native keeps them for the life of the runtime, and a malformed
  op never leaves its tables half-filled.

### Opcodes

| Op | Operands |
|---|---|
| `DEFINE_KEY` (1), `DEFINE_TYPE` (2), `DEFINE_STRING` (3) | ID, side index of the name or text |
| `DEFINE_STYLE` (4) | style ID, entry count, entries |
| `CREATE` (5) | `tag`, `typeId * 4 + flags`, side index of the fiber, `parent` if flag 1, inline text if flag 2, props block |
| `CREATE_TEXT` (6) | `tag`, `textIndex * 2 + hasParent`, `parent` if set |
| `UPDATE` (7) | `tag`, props block |
| `TEXT` (8) | `tag`, side index of the text |
| `APPEND` (9), `REMOVE` (11) | parent tag, child tag |
| `INSERT` (10) | parent tag, child tag, before tag |
| `HIDE` (12), `UNHIDE` (13) | `tag` |
| `ADOPT` (14) | `tag`, side index of the fiber: a replayed node takes a JavaScript instance ([snapshots](/architecture/snapshots)) |
| `DEFINE_TEMPLATE` (15), `INSTANTIATE` (16) | A folded block's static nodes, defined once, and one mounted copy of them ([Folded blocks](#folded-blocks)) |
| `LIST_CONFIG` … `LIST_SIGNAL` (17–23) | LoomList: settings, data splices, item fields, commands, row programs, cells, item signals |

The reader rejects an unknown opcode, a definition in the ops region and an op in `defs`.

The format has a version, `PROTOCOL_VERSION` in `LoomBuffer.js` and `kProtocolVersion` in
`LoomCommitFormat.h`. Development builds check that the two match ([Building a renderer](/architecture/renderers#version-check)).

### Props

A props block is `nProps, entries…, nStyle, entries…`. Each entry is two slots: `keyId * 8 + kind`,
then a value.

<LoomDiagram name="jsrentry" />

```text
<View testID="row" opacity={0.5} onLayout={fn} style={[s.row, {height: 40}]} />

nProps=3   key(testID)*8+STRING  str#7          # "row", interned
           key(opacity)*8+NUMBER 0.5
           key(onLayout)*8+TRUE  -              # a function: only its presence crosses
nStyle=2   STYLE_REF  s.row's ID
           key(height)*8+NUMBER 40
```

| Kind | Value slot |
|---|---|
| `NUMBER` (0) | the number |
| `TRUE` (1), `FALSE` (2) | unused (a function prop is written as `TRUE`) |
| `RESET` (3) | unused: the prop was `null`, `undefined` or removed |
| `STRING` (4) | a string ID. Strings up to 32 characters are interned, up to 4096 of them |
| `SIDE` (5) | an index into `side`: longer strings, objects, arrays |
| `STYLE_REF` (6) | a registered style's ID (style sections only) |

Writing a `CREATE`:
1. Loop over the props, skipping `children`, `style`, null values and keys the type doesn't know
   (`type.attrs`).
2. Run `type.process[key]` where there is one (colors are cached, 512 entries).
3. Write the style section.

Writing an `UPDATE`:
1. **Check for no change.** `sameProps` first: if every value is identical, or a fresh copy with the
   same contents, nothing is written.
2. **Write what changed.** One pass over the new props writes the changed keys. A function counts as
   changed only when it appears or disappears. An object or array with a new reference is compared
   with the type's `diff` or with `deepDiffer`.
3. **Reset removed keys.** A second loop over the old props writes `RESET` for them, but only when the
   key count shows that some were removed.

### Styles

A style section is the node's whole style, as an ordered list of layers. JavaScript walks it and
never flattens or diffs it:
- **An array** is walked in order, and falsy entries are skipped.
- **A registered style** (one that `StyleSheet.create` returned) is one `STYLE_REF`. Loom's
  `StyleSheet.create` gives each style a hidden ID (`$$loomStyleId`). The first use sends its entries
  in a `DEFINE_STYLE`, processed once, up to 4096 styles.
- **Any other object** writes one entry per style key, and `RESET` for `null` or `undefined`.

**Style deltas.** On `RCTView`, `RCTText` and `RCTVirtualText`, an update that changes one plain-object
layer sends only the changed keys, as `nStyle = -(count + 2)`. It falls back to the whole section when
a key was removed, or when a later layer sets the changed key.

## Native side

### `loomCommit`

`LoomBindingLoomCommit.cpp`:

1. **Find the surface.** Its renderer is created by its first commit, and a commit for a surface
   that is gone returns.
2. **Read**, on the JavaScript thread (`LoomCommitReader.cpp`):
   - one pass over `defs`, then `ops`, produces a C++ op list;
   - JSI is touched only for the `side` entries the ops refer to;
   - each created node gets an identity, and its fiber is kept as a weak instance handle;
   - a custom native component's props are parsed into `Props` here, as Fabric does.
3. **Submit.** A commit runs inline when it is small (64 op units) and recent small commits were cheap
   (a moving average under 3 ms), or when `inlineCommits` is on. Otherwise it goes to the worker.
   A commit that touches text runs synchronously when the host can't measure text off the UI thread.
4. **Apply** (`LoomCommitApply.cpp`), through the renderer's core API:

   | Op | Core call |
   |---|---|
   | `CREATE` | merge the style, `createNode`, insert into the parent named in the op |
   | `UPDATE` | a props patch (`cloneNodeWithNewProps`); a commit of updates only may go paint-only (`tryCommitPaintOnlyProps`) and skip layout |
   | `TEXT` | `updateRawText` |
   | `APPEND`, `INSERT`, `REMOVE` | `insertChildTag`, `removeChildTag` |
   | `HIDE`, `UNHIDE` | `setOffscreenHidden` |
   | `ADOPT` | `setInstanceHandle` |

   `HIDE` takes the node out of layout, even when a native component supplies its own Yoga
   style. `UNHIDE` restores the component's current display value.

   Then `completeRoot` lays out and builds the mount batch for the main thread.
5. **Validate (native debug builds only).** Before applying, every tag an op names must exist or be
   created earlier in the commit, and every ID must be defined. A failure aborts the commit with the
   op's offset. It doesn't throw into JavaScript, because React has already finished its mutation
   phase. Release builds skip validation; an op that fails is skipped and logged once per commit.

`REMOVE` deletes the node and its subtree. React never reinserts a removed node, so tags the renderer
dropped are forgotten by the reader (their parsed props) and the apply step (their style baselines).

### Styles and the React baseline

<LoomDiagram name="jsrstyle" />

```text
layers   [s.row {height: 40, opacity: 1}]  [{opacity: 0.5}]
merged   {height: 40, opacity: 0.5}           # last layer wins; RESET removes a key
baseline {height: 40, opacity: 1}             # what React last committed for this node
patch    {opacity: 0.5}                       # merged vs baseline; a removed key is sent as null
```

- **Only `loomCommit` writes the baseline.** `setNativeProps`, Native Animated and Reanimated write the
  node's props but never its baseline. So a re-render with an equal style applies nothing, and leaves
  an animated value in place, as in Fabric.
- **A key that is both a style key and a top-level prop** (`backgroundColor`, `tintColor`) is applied
  from the top-level entries first, then from the style diff.
- **The definition tables** (keys, types, strings, styles; `Tables` in `LoomCommitFormat.h`) are
  append-only and only the JavaScript thread uses them. A key ID is resolved to its name once, in the
  reader. A registered style is parsed once and shared by every node that uses it.
- **One props map per node.** The apply step builds one `LoomProps` per node, typed values sorted by key
  ([Props](/architecture/platforms#props)). The public
  formats are made from it only for the nodes that need one: `ReadableMap` for Android view managers,
  `RawProps` for custom component descriptors, and `NSDictionary` for iOS legacy interop.

### Node handles

`loomNode(tag, componentName, fiber)` returns the host object that a `ref`'s public instance,
NativeDOM and `getNodeFromInternalInstanceHandle` users expect:
- **It never waits for the worker.** It uses the identity the reader assigned, so a node from a commit
  that hasn't been applied yet already has a handle.
- **Reanimated's shadow node is made where needed.** The compatibility shadow node that
  `shadowNodeFromValue` needs is created only for components that need one.
- **Handles to a removed node do nothing.**

## Folded blocks

The `fold` feature of the Babel plugin compiles a tree of two or more host elements into one block:

```tsx
// What you write
<View style={s.card}>
  <Text style={s.title}>{title}</Text>
  <Text>{count} items</Text>
</View>
```

```js
// What the compiler emits (shape)
const _desc = define(/* the three nodes, their static props, two slots */);   // module scope
block(_desc, key, [title, count], /* holes */ []);
```

With `jsFold` on, React sees one host fiber of type `LoomBlock:<id>` instead of three:
- **The block's static part is defined natively once,** as a `DEFINE_TEMPLATE`. Each mount sends one
  `INSTANTIATE` with its slot values, and the reader expands it into the nodes' `CREATE` ops.
- **An update writes only the slots that changed:** here a `TEXT` for `title`, or one for `count`.
- **Children that aren't host nodes stay ordinary React children of the block,** in hole order. That
  covers a component with children, a fragment and an expression. Text and signal slots are written
  directly.
- **Hydration** adopts a block's nodes like any others.

With another renderer, or with `jsFold` off, `block` builds the elements the JSX would have made, so
one bundle runs everywhere. A tree the plugin can't decide is left as JSX, for example one with
spread props, a string child of a `View`, or a key below the root.

## Where work runs

| Work | Where | Why |
|---|---|---|
| Which props changed; dropping unknown keys; walking styles; `process` | JavaScript | Both prop objects are there, and in-engine work is cheaper than JSI |
| Reading the buffer, converting `side` values | C++, JavaScript thread | JSI is only legal there |
| Merging style layers, diffing against the baseline | C++, apply thread | Typed values, compared in place |
| Layout, text measurement, the mount batch | C++, worker or inline | As for every Loom commit |
| Applying views | Main thread | One batch |
| Events, the responder, public instances | JavaScript | [JS events](/architecture/js-events) |

**Scheduling and priority.** React's scheduler is React Native's native one
(`scheduler/index.native.js`), on whichever thread runs JavaScript. The update priority is one
variable in the host config. The event dispatcher sets it for the duration of an event's batch, so a
press handler's update is discrete work and a scroll handler's is continuous. Discrete updates flush
through `queueMicrotask`, as in React Native.

## Extending it

- **The writer is plain functions** (`writeProps`, `writeStyle`, `writeEntry`, `writeCreate`,
  `writeOp`), so other modules write the same entries. Signal bindings and folded blocks do.
- **The reader dispatches opcodes through one table,** so a new op adds a handler and touches no other.
- **Tags come from one allocator,** `allocateTags(n)`, which can reserve a contiguous range.
- **Instance handles are opaque to native.** Native returns whatever `side` value `CREATE` named. A
  block's inner nodes use this for their pseudo-fibers, and `eventPath(handle)` resolves their events.

## Testing it

- **Jest:** `src/Libraries/Renderer/loom/__tests__/` runs the host config, blocks, signals and snapshots
  against `react-reconciler` 0.34.
- **C++:** `src/ReactCommon/react/renderer/loom/tests` and `hosts/headless/tests` run the core without a
  device.
- **Profiling:** `loomCommitStats()` returns per-commit numbers when profiling is on: buffer sizes, op
  counts by code, read, submit and apply time, and nodes created, updated and removed.
- **Comparing renderers:** the bench app runs both JS renderers from one build. It logs what the
  writer sends for each node (`apps/loom-bench-app/src/bench/differential.ts`), and counts native views
  per screen against stock (`apps/loom-bench-app/bench/view-counts.js`).
