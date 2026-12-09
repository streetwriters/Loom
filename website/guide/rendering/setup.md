---
aside: false
---

# Turning it on

This page shows how to switch an app to the Loom JS renderer, how to check which renderer is
running, and how to compare the two. You need the Loom native renderer installed first
([Getting started](/guide/start/getting-started)).

## The setting

The JS renderer is chosen when the app is bundled, and only that one is in the bundle. Loom's
Metro integration bundles the Loom JS renderer unless the app asks for `fabric` (React Native's
renderer):

```js
// metro.config.js
module.exports = withLoom(config, __dirname, {jsRenderer: 'fabric'});
```

With Expo, set it in the config plugin, which writes that option when it adds `withLoom`:

```json
["react-native-loom", {"jsRenderer": "fabric"}]
```

`npx react-native-loom setup --js-renderer fabric` does the same in a bare app. The plugin and
`setup` add `withLoom` once: to change the renderer later, edit the `withLoom` line. A
`LOOM_JS_RENDERER` environment variable sets it for one bundle without editing the file.

## Checking which one runs

```js
import {Loom} from 'react-native-loom';

console.log(Loom.jsRenderer); // 'loom' or 'fabric'
```

## Requirements

The Loom JS renderer runs React 19.3 through its own copy of React's reconciler. Loom's Metro
integration checks the versions when it bundles and fails the build with a message when they don't
match. It also requires the `scheduler` package to resolve to its React Native build, which is the
default in a React Native app.

## Comparing the two renderers

Each renderer needs its own build: bundle one with the default and one with `jsRenderer: 'fabric'`.
On a low-end phone, alternate the two (A, B, A, B) in one sitting rather than running all of A and
then all of B: these phones slow down by 15 to 20 percent as they warm up, which is bigger than many
of the differences you want to see.
