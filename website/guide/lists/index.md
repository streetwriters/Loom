---
aside: false
---

# LoomList

LoomList is a list component whose scrolling runs no JavaScript. Rows are ordinary React components;
Loom renders a few of each kind once and then reuses them natively for every item that scrolls into
view. Read this section if your app has feeds, chats, or long lists that stutter on Android, or if you
want per-row state (liked, expanded, selected) without re-rendering rows.

```tsx
import {LoomList} from 'react-native-loom';

<LoomList
  data={posts}
  keyExtractor={post => post.id}
  renderItem={({item}) => <PostRow post={item} />}
/>
```

## Why

React Native's lists render rows in JavaScript. FlatList mounts a new row component for each item
that comes into view and unmounts the ones that leave. FlashList reuses mounted rows, but each reused
row still renders again in JavaScript with its new item. Either way, scrolling fast means JavaScript
working every frame, and on a phone where JavaScript is slow that work is what you see: blank rows,
dropped frames, and taps that wait.

LoomList moves that work to native code. Each row type has a small pool of cells. A cell is your row
component, rendered once with a real item. The Babel plugin records how the item reaches the row's
views (this text shows `item.title`, this view is hidden when `item.image` is empty, this count is
`item.likes + 1` when liked), and native code evaluates those recorded bindings to show any other item
in the same cell. Scrolling picks a free cell, applies the next item's values and lays the row out,
all off the JavaScript thread.

For a row like this:

```tsx
function PostRow({post}: {post: Post}) {
  return (
    <View style={{opacity: post.read ? 0.6 : 1}}>
      <Text>{post.title}</Text>
      <Text>{post.likes} likes</Text>
    </View>
  );
}
```

the plugin records three bindings, roughly:

```text
View.style.opacity  ←  item.read ? 0.6 : 1
Text #1             ←  item.title
Text #2             ←  item.likes + " likes"
```

When a cell scrolls in to show item 512, native evaluates those three lines for item 512 and
writes the results to the cell's views. No JavaScript runs.

::: tip Think of a theatre's name cards
A theatre doesn't build a new seat for every guest. It keeps the seats and swaps the name card on
each one. FlatList builds a new seat for each guest who arrives. FlashList keeps the seats but asks
JavaScript to write every card by hand. LoomList hands native a template ("the card says
`item.title`"), and native fills in the cards itself while the list scrolls.
:::

<LoomDiagram name="listcells" />

JavaScript still runs, but only when something happens that needs it:
- the data changes: the list sends the changed fields to native, and no row renders;
- the list comes to rest: each visible row whose cell now shows another item renders once, all in one
  update, so its handlers and effects belong to the item on screen and a tap needs no render;
- a row's own state changes, for example a like;
- the pool needs another cell for a row type.

## When a row can't be bound

Not every row can be compiled this way. If a row's output depends on the item in a way the plugin
can't follow (an unknown function call over item data, the item passed to a hook), that row type falls
back to **values mode**: its cells render in JavaScript for each item they show, the way FlashList
works. The list stays correct; that type just scrolls with JavaScript. Development builds log the
reason once and show it in DevTools, so you can fix it.
[Rows and state](/guide/lists/rows) explains what can be bound.

<LoomDiagram name="listmodes" />

## What it supports

- Vertical and horizontal lists, grids and masonry layouts, full-width items in a grid.
- Sections with sticky headers, sticky items, list headers, footers and an empty view.
- Starting at an item, scrolling to an item or offset, keeping the bottom of a chat in view.
- Pagination in both directions, viewability, and an event for items that came into view.
- Pull to refresh, and drag to reorder.
- Per-item state that survives scrolling, and Loom stores as data.
- First-screen snapshots: the visible rows appear before JavaScript loads.

## Requirements

LoomList needs the Loom JS renderer and the Babel plugin (`react-native-loom/babel`), which records
the row bindings. It doesn't work on React Native's own renderer.

A release bundle records bindings only for the components a list can show in a cell: the ones its
`renderItem`, section and header props render, the app files those import, and the packages they use.
The rest of the app compiles as plain components, so it adds nothing to the bundle. A render prop
the compiler can't follow, such as a `renderItem` passed in through a component's props, keeps the
bindings for every component. A component it misses still renders in a cell, from JavaScript.

## The section

| Page | Read it to |
|---|---|
| [Getting started](/guide/lists/basics) | Render a list, choose row types, add headers |
| [Rows and state](/guide/lists/rows) | Write rows that bind natively, and keep state per item |
| [Layouts](/guide/lists/layouts) | Grids, masonry, horizontal lists, sections, sticky rows |
| [Scrolling](/guide/lists/scrolling) | Initial position, scrolling from code, chats, pagination |
| [Reordering](/guide/lists/reorder) | Let users drag rows into a new order |
| [Coming from FlatList](/guide/lists/from-flatlist) | Move an existing list over |
