# Loom adapter for uniwind

Keeps Loom's view folding working with Uniwind 1: a tree whose `View` and `Text` Uniwind replaced still renders as one block, its `className`s resolve to the same styles, and a theme or orientation change updates the folded nodes with no render.

**Temporary.** This adapter imports Uniwind files that are not part of its public API. It exists until Uniwind ships `loomHost` on its components itself; Loom's public API for libraries (`loomHost`) is still being settled and may change before it is stable. What Uniwind needs to do is listed in the [UI kits](../../../../website/docs/compatibility/libraries.md#ui-kits) docs.

Written for `uniwind` 1.x (tested on 1.14.1). It runs when the installed major version and the files it imports match `../js.json`, and sets nothing if what it imports looks different.

## Why it exists

Uniwind's `View` and `Text` resolve `className` with a hook (`useStyle`): `UniwindStore.getStyles` with the `UniwindContext` (scoped theme, variables), and a `UniwindListener` subscription to the dependencies of the result. A folded block has no wrapper per node, so the adapter puts `loomHost` (`mapsProps`) on both: the same `getStyles` call as a plain function, the context read at the block, and the same subscription, which re-resolves the node when it fires.

`Text` adds what Uniwind's `Text` adds (line and word breaks from the style, `numberOfLines` from line clamping, the accent color as `selectionColor`), except its pressed state: a `Text` with a press handler is never folded, so a folded `Text` is never pressed.

## What upstream would need to remove it

Uniwind exporting `loomHost` itself: its store, listener and context then stay private.
