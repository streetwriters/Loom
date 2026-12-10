# Loom adapter for react-native-unistyles

Keeps Loom's [view folding](../../../../website/docs/rendering/folding.md) working with Unistyles 3: a tree whose `View` and `Text` Unistyles' Babel plugin replaced still renders as one block, and a theme switch still reaches every styled node from C++. Loom loads it when a supported Unistyles is installed; there is nothing to configure.

**Temporary.** This adapter imports Unistyles files that are not part of its public API. It exists until Unistyles ships `loomHost` on its components itself; Loom's public API for libraries (`loomHost`) is still being settled and may change before it is stable. What Unistyles needs to do is listed in the [UI kits](../../../../website/docs/compatibility/libraries.md#ui-kits) docs.

Written for `react-native-unistyles` 3.x (tested on 3.8.1). It runs when the installed major version and the files it imports match `../js.json`, and sets nothing if what it imports looks different: those trees then render unfolded, as before.

## Why it exists

Unistyles' `View` and `Text` are wrappers. For a style with a `unistyles_` key the wrapper passes the host a ref callback that calls `UnistylesShadowRegistry.add(ref, style, scope)` and returns a cleanup that calls `remove(ref)`: that link is how C++ finds the node when the theme changes. A folded block has no wrapper per node, so the block has to make the same calls.

The adapter puts `loomHost` (see [Supporting Loom in your library](../../../../website/docs/libraries/wrapping-view-text.md)) on those two components. For a node with a `unistyles_` style it returns the ref callback above, forwarding the caller's ref and reading `ScopedThemeContext` for the scope. For any other node it returns `undefined`, as Unistyles' wrapper renders a plain host then.

## What it depends on

The registry, `hasUnistyles` and `ScopedThemeContext` are files of Unistyles, not part of its public API. Loom's Metro resolver lets files under `adapters/` import a library's own files past its `exports` map (`integration/metro.js`), and `lib/jsAdapters.js` checks the installed version against `../js.json` for the Metro config and the Babel plugin. The block runtime loads the adapter once, before its first folded render.

## What upstream would need to remove it

Unistyles exporting `loomHost` itself, with the registry call inside its package: the registry then stays private, the adapter and the version list go away, and a new Unistyles release needs nothing from Loom.
